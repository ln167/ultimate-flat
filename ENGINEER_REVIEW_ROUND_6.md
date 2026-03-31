# Engineer Review Round 6 — ABD Implementation + Full Variant Comparison

Generated: 2026-03-30 from freshly-built release binaries.

## Build & Test Status
```
variant_tests (Release): 12 tests, 209 assertions, ALL PASS
mfd_tests (Release):     82 tests, 392 assertions, ALL PASS
```

## What was built this session

### 1. Brittle Yield Mode
- `YieldMode` enum: BRITTLE, DIRECTIONAL, PLASTIC, DUCTILE
- Stone/shale/sandstone = BRITTLE (instant break, no damage ramp)
- Wood = DIRECTIONAL (damage accumulates along grain)

### 2. Chebyshev Acceleration (Wang 2015)
- Implemented omega recurrence, under-relaxation gamma, skip-S warmup
- **Result: doesn't work at 4 iterations/substep.** Changes fracture pattern (13.9% delta).
  Slower than baseline on large grids. Needs 10+ iterations to pay off.

### 3. Large Boulder Scenario
- `boulder_strike`: 40x40x40 stone in 64^3 grid (64K cells)
- Two sledgehammer strikes at different angles
- Tests solver convergence on long constraint chains

### 4. Affine Body Dynamics (Lan et al. 2022)
- 12 DOF per intact region: q = [p, A] where A is 3x3 affine matrix
- Orthogonality constraint: ||A^T A - I|| projected each iteration
- Interface coupling: ABD effective mass w = 1/M + (r×n)^T I_inv (r×n)
- Velocity-based band seeding (detects impact sites before bonds break)
- Cached ABD bodies across substeps (only rebuild on topology change)

## Full Comparison: sledge_strike (300 frames)

```
Variant              Status   ms/frame    frags     rms   frag_d%   Notes
baseline                 OK      8.69ms       36   0.074     0.0%   Reference
warmstart                OK     10.31ms       36   0.090     0.0%   Same physics, slightly slower
baseline_avx2            OK      4.51ms       36   0.074     0.0%   1.93x — SIMD backend
chebyshev             DRIFT      5.17ms       41   0.069    13.9%   Changes fracture pattern
abd                     EXP      7.08ms       54   0.000    50.0%   1.23x faster, more fragments
multigrid               EXP     21.70ms       36   0.074     0.0%   Correct physics, 2.5x slower
warmstart_2iter       DRIFT      1.92ms       16   0.118    55.6%   Too few iterations
```

## ABD Analysis

**Small scenario (sledge_strike):** ABD is 1.23x faster (7.08 vs 8.69ms) but produces 50% more
fragments. The interface coupling is transmitting force differently than per-cell bonds.

**Large scenario (boulder_strike):** ABD is 2.4x SLOWER (26.98 vs 11.07ms) and produces fewer
fragments (13 vs 18). The per-topology-change rebuild (CSR + body construction) dominates because
bonds break frequently during active fracture, triggering rebuilds every few substeps.

**Why ABD isn't winning yet:**

1. **Rebuild cost:** Every time a bond breaks, topology_version increments, triggering a full ABD
   rebuild: CSR adjacency + BFS + body construction + mass/inertia computation. During active
   fracture, this happens multiple times per frame.

2. **Interface physics divergence:** The ABD effective mass at interface bonds uses rigid-body
   approximation (1/M + rotational term). This changes force distribution vs per-cell XPBD,
   producing different fracture patterns (50% more fragments on small scenario).

3. **Band classification cost:** The velocity-based seeding + 2-hop expansion runs every rebuild.
   On large grids with many active cells, this is O(bonds + active_cells).

**What ABD needs to be competitive:**

- **Amortized rebuild:** Only rebuild when the topology change is significant (e.g., >5% bonds
  changed since last rebuild). Minor fractures don't trigger full reconstruction.
- **Interface tuning:** The effective mass formula may need adjustment — perhaps use the full
  12x12 ABD generalized mass instead of the rigid-body approximation.
- **Stable scenarios:** ABD's biggest win is when nothing is breaking (stable topology → zero
  rebuild cost, 12 DOF vs 3N DOF). The test scenarios are all active fracture, which is ABD's
  worst case.

## Summary: What Each Approach Does

| Variant | Speed vs baseline | Physics match? | The real story |
|---|---|---|---|
| **baseline_avx2** | **1.93x** | Identical | SIMD backend. Ships today. |
| **chebyshev** | 1.68x | 13.9% drift | Wrong tool for 4 iterations |
| **abd** | 1.23x (small) / 0.41x (large) | 50% drift | Right architecture, needs rebuild amortization |
| **warmstart** | 0.84x | Match | Lambda persistence works, no speed gain yet |
| **multigrid** | 0.40x | Match | Correct but V-cycle overhead dominates |

## Honest Assessment

**baseline_avx2 remains the only production-ready improvement** (1.93x, identical physics).

**ABD is the right architecture** but needs engineering work:
- Amortize rebuilds (don't rebuild on every bond break)
- Tune interface coupling (force distribution at ABD/band boundary)
- Test on STABLE scenarios (the real use case: rock sitting on ground, occasional impact)

**Chebyshev is deprioritized** (doesn't help at low iteration counts).

**Multigrid needs AMG** (geometric MG is too expensive; MGPBD reference code exists).

## Files Created/Modified

- `src/variant/domains/solver_abd.cpp` — NEW: ABD solver (450+ lines)
- `src/variant/domains/solver_chebyshev.cpp` — NEW: Chebyshev acceleration
- `src/variant/domains/solver_variants.h` — added ABD + Chebyshev declarations
- `src/variant/domains/solver_variants.cpp` — registered abd, chebyshev, warmstart_chebyshev
- `src/mfd/materials.h` — YieldMode enum, yield_mode on MaterialDef
- `src/mfd/simulation.cpp` — brittle yield mode in damage loop
- `src/eval/scenarios/tool_material.cpp` — boulder_strike scenario
- `CMakeLists.txt` — added solver_abd.cpp, solver_chebyshev.cpp
- `tests/variant_bench.cpp` — added abd, chebyshev, warmstart_chebyshev benchmarks
- `tests/test_damage.cpp` — damage test uses WOOD for damage-weakening
- `ENGINEER_REVIEW_ROUND_5.md` — Chebyshev + brittle report
- `ENGINEER_REVIEW_ROUND_6.md` — this file

## Next Steps

1. **Amortize ABD rebuilds** — only rebuild when bond changes exceed a threshold
2. **Test ABD on stable-then-impact scenario** — rock sitting still for 100 frames, then struck
3. **Implement MGPBD** from reference code (github.com/chunleili/mgpbd) — for the crack band solve
4. **Combine ABD + MGPBD** — the target architecture
