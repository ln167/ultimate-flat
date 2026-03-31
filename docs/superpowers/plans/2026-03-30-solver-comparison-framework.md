# Solver Comparison Framework — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a rigorous benchmark harness, clean up mislabeled solvers, then build and validate each solver one at a time from simplest to most complex, comparing at every step.

**Architecture:** Direct benchmark harness (no game loop) calls solver functions on snapshotted SolverState+BondSystem. Every solver sees bit-identical input. Measures wall time and constraint violation RMS. Two scales: 512 cells (8^3) and 4096 cells (16^3).

**Tech Stack:** C++, Google Benchmark, existing mfd library (SolverState, BondSystem, VoxelGrid)

**Spec:** `docs/superpowers/specs/2026-03-30-solver-comparison-framework-design.md`

---

## Phase 1: Cleanup + Benchmark Harness + Existing Solvers

### Task 1: Clean up mislabeled solver and revert half-applied changes

The file `solver_mgpbd.cpp` is NOT MGPBD — it's our lambda-space PCG + geometric multigrid invention. The `disable_fracture` SimConfig addition is half-applied and unnecessary (we're building a direct harness instead).

**Files:**
- Rename: `src/variant/domains/solver_mgpbd.cpp` → `src/variant/domains/solver_pcg_geomg.cpp`
- Modify: `src/variant/domains/solver_variants.h`
- Modify: `src/variant/domains/solver_variants.cpp`
- Modify: `CMakeLists.txt`
- Modify: `tests/variant_bench.cpp`
- Modify: `src/mfd/simulation.h` (revert disable_fracture)
- Modify: `src/mfd/simulation.cpp` (revert disable_fracture)
- Modify: `src/variant/variant_runner.cpp` (revert disable_fracture override)

- [ ] **Step 1: Rename solver_mgpbd.cpp to solver_pcg_geomg.cpp**

```bash
cd C:/Users/user1/dev/projects/ultimate-flat
mv src/variant/domains/solver_mgpbd.cpp src/variant/domains/solver_pcg_geomg.cpp
```

- [ ] **Step 2: Update the file header comment in solver_pcg_geomg.cpp**

Replace the first line:
```
// MGPBD: Multigrid-Preconditioned Conjugate Gradient for XPBD
```
With:
```
// PCG + Geometric Multigrid for XPBD (Lambda-Space)
// NOTE: This is NOT the MGPBD paper (Li 2025). This is our own formulation:
//   lambda-space system (G + Ã)λ = -C solved with PCG + geometric MG preconditioner.
//
// KNOWN ISSUE: The system matrix caches bond direction normals (n1·n2 dot products)
// computed from positions at build time. The matrix only rebuilds on topology_version
// change. Across multiple substeps, positions move and normals drift, making the
// off-diagonal coupling terms stale. This affects convergence accuracy. A correct
// implementation would rebuild the system matrix every substep, but that adds cost.
// For the benchmark comparison, this means pcg_geomg convergence numbers include
// this approximation error. PCG+Jacobi (no off-diagonal caching) does not have
// this issue and serves as a cleaner reference.
```

- [ ] **Step 3: Rename the function from solver_mgpbd_substep to solver_pcg_geomg_substep**

In `solver_pcg_geomg.cpp`, rename the function. In `solver_variants.h`, replace the declaration:
```cpp
// ── PCG + Geometric Multigrid (lambda-space, our formulation) ──
void solver_pcg_geomg_substep(SolverState& state, BondSystem& bonds,
                                float dt, int num_iterations,
                                SolverWorkers* workers, bool use_simd);
```

Remove the old `solver_mgpbd_substep` declaration.

- [ ] **Step 4: Update solver_variants.cpp registration**

Change the registration from `"mgpbd"` to `"pcg_geomg"`:
```cpp
{
    VariantDef v;
    v.name = "pcg_geomg";
    v.description = "PCG + geometric MG preconditioner, lambda-space (our formulation, no paper)";
    v.solver_fn = solver_pcg_geomg_substep;
    v.experimental = true; // unvalidated
    register_variant(v);
}
```

- [ ] **Step 5: Update CMakeLists.txt**

Replace `solver_mgpbd.cpp` with `solver_pcg_geomg.cpp` in the variant library source list.

- [ ] **Step 6: Update variant_bench.cpp**

Replace `"mgpbd"` with `"pcg_geomg"` in the BM_VariantRun BENCHMARK_CAPTURE line.
Remove the entire BM_FixedWork function AND all BM_FixedWork BENCHMARK_CAPTURE lines
(we're building a separate harness). Remove the static `no_fracture` and `merged` arrays too.

- [ ] **Step 7: Revert disable_fracture from SimConfig**

In `src/mfd/simulation.h`, remove `bool disable_fracture = false;` from SimConfig.

In `src/mfd/simulation.cpp`, remove the `if (config.disable_fracture) goto next_substep;` line and the `next_substep: (void)0;` label.

In `src/variant/variant_runner.cpp`, remove the `disable_fracture` config override handler.

- [ ] **Step 8: Update solver-theory.md Section 8 item 10**

Replace the current item 10 description:
```
10. 🔵 **MGPBD (AMG + PCG)** — THE PRIORITY. Fixes XPBD's fundamental low-frequency
    convergence stalling. Reference code at github.com/chunleili/mgpbd. Currently implementing
    as solver_mgpbd.cpp: per-axis PCG with geometric AMG V-cycle preconditioner.
```
With:
```
10. ⬜ **MGPBD (AMG + PCG)** — NOT YET IMPLEMENTED. The file previously called
    solver_mgpbd.cpp was our own lambda-space PCG+geoMG invention (now renamed to
    solver_pcg_geomg.cpp). The real MGPBD (Li 2025, position-space PD + AMG) is a
    separate task. Reference code at github.com/chunleili/mgpbd.
    See: docs/superpowers/plans/2026-03-30-solver-comparison-framework.md Task 6.
```

- [ ] **Step 9: Build and verify**

```bash
cmake --build build/release --config Release --target variant_tests
build/release/tests/Release/variant_tests.exe
```

Expected: 12 tests, 209 assertions, ALL PASS.

- [ ] **Step 10: Commit**

```bash
git add -A
git commit -m "cleanup: rename solver_mgpbd to solver_pcg_geomg, revert disable_fracture

The lambda-space PCG+geoMG solver is our own formulation, not MGPBD.
Honest labeling. disable_fracture was a half-applied hack; replacing
with a proper direct benchmark harness."
```

---

### Task 2: Add constraint violation RMS function

The existing `compute_bond_constraint_rms` computes force RMS, which depends on stiffness/compliance and differs between solvers even when constraint satisfaction is identical. We need a position-based constraint violation RMS: `sqrt(mean(C_b^2))` where `C_b = |x_a - x_b| - d_0`.

**Files:**
- Modify: `src/variant/domains/solver_metrics.h`
- Modify: `src/variant/domains/solver_metrics.cpp`

- [ ] **Step 1: Add declaration to solver_metrics.h**

```cpp
// Constraint violation RMS: sqrt(mean((|x_a - x_b| - d_0)^2)) for active bonds.
// Measures how well the solver satisfied constraints, independent of stiffness.
// Lower = better converged. All solvers on the same problem should be compared on this.
float compute_constraint_violation_rms(const SolverState& state, const BondSystem& bonds);
```

- [ ] **Step 2: Add implementation to solver_metrics.cpp**

```cpp
float compute_constraint_violation_rms(const SolverState& state, const BondSystem& bonds) {
    if (bonds.count == 0) return 0.0f;
    double sum_sq = 0.0;
    uint32_t active = 0;
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        float dx = state.px[bonds.cell_a[b]] - state.px[bonds.cell_b[b]];
        float dy = state.py[bonds.cell_a[b]] - state.py[bonds.cell_b[b]];
        float dz = state.pz[bonds.cell_a[b]] - state.pz[bonds.cell_b[b]];
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        float C = dist - bonds.rest_distance[b];
        sum_sq += static_cast<double>(C) * C;
        active++;
    }
    if (active == 0) return 0.0f;
    return static_cast<float>(std::sqrt(sum_sq / active));
}
```

- [ ] **Step 3: Build and verify**

```bash
cmake --build build/release --config Release --target variant_tests
build/release/tests/Release/variant_tests.exe
```

Expected: ALL PASS (no tests call the new function yet).

- [ ] **Step 4: Commit**

```bash
git add src/variant/domains/solver_metrics.h src/variant/domains/solver_metrics.cpp
git commit -m "feat: add constraint violation RMS for fair solver convergence comparison"
```

---

### Task 3: Build Benchmark 1 harness (solver_compare.cpp)

Direct benchmark harness. No Simulation, no game loop. Creates SolverState + BondSystem, applies fixed forces, calls solver functions, measures wall time + constraint violation RMS.

**Files:**
- Create: `tests/solver_compare.cpp`
- Modify: `tests/CMakeLists.txt`

- [ ] **Step 1: Create solver_compare.cpp**

```cpp
// Solver Comparison Benchmark — Fair, fixed-workload speed + convergence test.
// See: docs/superpowers/specs/2026-03-30-solver-comparison-framework-design.md
//
// No Simulation. No game loop. No fracture. Same bonds every measurement.
// Creates SolverState + BondSystem directly, applies fixed force, calls solver,
// measures wall time + constraint violation RMS.
//
// Two scales:
//   SmallBlock: 8x8x8 stone = 512 cells   (tests overhead sensitivity)
//   LargeZone: 16x16x16 stone = 4096 cells (tests algorithmic scaling)
//
// Usage:
//   solver_compare                                     Run all
//   solver_compare --benchmark_filter="Large"          Just large scale
//   solver_compare --benchmark_filter="baseline"       Just baseline

#include <benchmark/benchmark.h>
#include "mfd/simulation.h"
#include "mfd/bonds.h"
#include "mfd/solver.h"
#include "mfd/materials.h"
#include "variant/domains/solver_variants.h"
#include "variant/domains/solver_metrics.h"
#include <cstring>
#include <vector>

// ── Snapshot: exact solver+bond state to restore between measurements ──

struct SolverSnapshot {
    std::vector<float> px, py, pz;
    std::vector<float> prev_px, prev_py, prev_pz;
    std::vector<float> vx, vy, vz;
    std::vector<float> inv_mass;
    std::vector<uint32_t> active_cells;
    uint32_t active_count;
    uint32_t count;

    // Bond state
    std::vector<float> lambda;
    std::vector<float> force;
    uint32_t topology_version;

    void capture(const SolverState& s, const BondSystem& b) {
        px = s.px; py = s.py; pz = s.pz;
        prev_px = s.prev_px; prev_py = s.prev_py; prev_pz = s.prev_pz;
        vx = s.vx; vy = s.vy; vz = s.vz;
        inv_mass = s.inv_mass;
        active_cells = s.active_cells;
        active_count = s.active_count;
        count = s.count;
        lambda = b.lambda;
        force = b.force;
        topology_version = b.topology_version;
    }

    void restore(SolverState& s, BondSystem& b) const {
        s.px = px; s.py = py; s.pz = pz;
        s.prev_px = prev_px; s.prev_py = prev_py; s.prev_pz = prev_pz;
        s.vx = vx; s.vy = vy; s.vz = vz;
        s.inv_mass = inv_mass;
        s.active_cells = active_cells;
        s.active_count = active_count;
        s.count = count;
        b.lambda = lambda;
        b.force = force;
        b.topology_version = topology_version;
    }
};

// ── Setup: create a solid stone block, generate bonds, apply force ──

struct TestFixture {
    VoxelGrid grid;
    BondSystem bonds;
    SolverState state;
    SolverSnapshot snap;
    int dim;

    void setup(int grid_dim) {
        dim = grid_dim;

        // Init grid
        grid.init(grid_dim, 0.05f);

        // Fill solid stone block. y=0 row is NOT filled (air gap = static ground).
        // Cells at y=1 bond downward to the air gap and get inv_mass=0 from
        // init_solver_from_grid (no solid neighbor below), providing static support.
        // This prevents freefall and gives the "block sitting on ground" scenario.
        for (int z = 1; z < grid_dim - 1; z++)
            for (int y = 1; y < grid_dim - 1; y++)  // start at y=1, not y=0
                for (int x = 1; x < grid_dim - 1; x++)
                    grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

        // Generate bonds and solver state
        generate_bonds(bonds, grid);
        init_solver_from_grid(state, grid);

        // Pin the bottom layer (y=1) as static support:
        // set inv_mass=0 so the solver treats them as immovable anchors.
        for (int z = 1; z < grid_dim - 1; z++)
            for (int x = 1; x < grid_dim - 1; x++) {
                uint32_t idx = static_cast<uint32_t>(grid.index(x, 1, z));
                if (idx < state.count) state.inv_mass[idx] = 0.0f;
            }
        // Rebuild active cell index (some cells now have inv_mass=0)
        state.active_cells.clear();
        for (uint32_t i = 0; i < state.count; i++)
            if (state.inv_mass[i] > 0.0f) state.active_cells.push_back(i);
        state.active_count = static_cast<uint32_t>(state.active_cells.size());

        // Apply fixed force: top face cells get vy = -5 m/s (downward sledgehammer)
        int top_y = grid_dim - 2;
        for (int z = 1; z < grid_dim - 1; z++) {
            for (int x = 1; x < grid_dim - 1; x++) {
                uint32_t idx = static_cast<uint32_t>(grid.index(x, top_y, z));
                if (idx < state.count && state.inv_mass[idx] > 0.0f) {
                    state.vy[idx] = -5.0f;
                }
            }
        }

        // Snapshot
        snap.capture(state, bonds);
    }
};

// Global fixtures (built once, reused across benchmarks)
static TestFixture* g_small = nullptr;  // 8x8x8
static TestFixture* g_large = nullptr;  // 16x16x16

static void ensure_fixtures() {
    if (!g_small) {
        g_small = new TestFixture();
        g_small->setup(8);
    }
    if (!g_large) {
        g_large = new TestFixture();
        g_large->setup(16);
    }
}

// ── Benchmark function: run one solver through 10 substeps ──

using SolverFn = void(*)(SolverState&, BondSystem&, float, int, SolverWorkers*, bool);

static void run_solver_bench(benchmark::State& bm, TestFixture* fix,
                              SolverFn fn) {
    float dt = 1.0f / 600.0f; // substep dt (10 substeps at 60fps)
    int num_iterations = 4;
    int num_substeps = 10;

    for (auto _ : bm) {
        // Restore from snapshot — every iteration starts from identical state
        fix->snap.restore(fix->state, fix->bonds);

        // Run 10 substeps (same code path for all solvers, no branch)
        for (int s = 0; s < num_substeps; s++)
            fn(fix->state, fix->bonds, dt, num_iterations, nullptr, false);

        // Safety: verify no bonds broke (if they did, workload changed = unfair)
        for (uint32_t b = 0; b < fix->bonds.count; b++) {
            if (fix->bonds.broken[b]) {
                bm.SkipWithError("bond broke during benchmark — workload changed");
                return;
            }
        }

        // Record convergence (constraint violation RMS after solve)
        float rms = compute_constraint_violation_rms(fix->state, fix->bonds);
        bm.counters["rms"] = rms;
        bm.counters["bonds"] = static_cast<double>(fix->bonds.count);
    }
}

// ── Small scale (8x8x8 = 512 cells) ──

static void BM_Small_baseline(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_small, solver_substep);
}
static void BM_Small_warmstart(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_small, solver_warmstart_substep);
}
static void BM_Small_pcg_geomg(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_small, solver_pcg_geomg_substep);
}

BENCHMARK(BM_Small_baseline)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Small_warmstart)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Small_pcg_geomg)->Unit(benchmark::kMillisecond);

// ── Large scale (16x16x16 = 4096 cells) ──

static void BM_Large_baseline(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_large, solver_substep);
}
static void BM_Large_warmstart(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_large, solver_warmstart_substep);
}
static void BM_Large_pcg_geomg(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_large, solver_pcg_geomg_substep);
}

BENCHMARK(BM_Large_baseline)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Large_warmstart)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Large_pcg_geomg)->Unit(benchmark::kMillisecond);

BENCHMARK_MAIN();
```

- [ ] **Step 2: Add solver_compare to tests/CMakeLists.txt**

Add after the solver_bench target:
```cmake
# ---- Solver comparison benchmark (fair, fixed-workload) ----
# See: docs/superpowers/specs/2026-03-30-solver-comparison-framework-design.md
add_executable(solver_compare
    solver_compare.cpp
)
target_link_libraries(solver_compare PRIVATE
    variant
    eval
    mfd
    benchmark::benchmark
    engine_core
)
```

- [ ] **Step 3: Build**

```bash
cmake -B build/release -DCMAKE_BUILD_TYPE=Release -S .
cmake --build build/release --config Release --target solver_compare
```

Expected: clean compile.

- [ ] **Step 4: Run and record first fair numbers**

```bash
build/release/tests/Release/solver_compare.exe --benchmark_repetitions=5
```

Record the output. This is the first real fair comparison data.

- [ ] **Step 5: Commit**

```bash
git add tests/solver_compare.cpp tests/CMakeLists.txt
git commit -m "feat: add solver_compare benchmark harness (fixed-workload, no fracture)

Direct harness: no Simulation, no game loop. Creates SolverState + BondSystem,
applies fixed force, calls solver function, measures wall time + constraint
violation RMS. Every solver sees bit-identical input.

Two scales: 8^3 (512 cells) and 16^3 (4096 cells).
Solvers: baseline GS, warmstart, pcg_geomg."
```

---

## Phase 2: New Tier 1 Solvers

### Task 4: Build PCG + Jacobi solver

Simplest global solver. Textbook PCG with diagonal (Jacobi) preconditioning on the lambda-space system `(G + Ã)λ = -C`. No multigrid. This validates that PCG helps at all over GS.

**Files:**
- Create: `src/variant/domains/solver_pcg_jacobi.cpp`
- Modify: `src/variant/domains/solver_variants.h`
- Modify: `src/variant/domains/solver_variants.cpp`
- Modify: `CMakeLists.txt`
- Modify: `tests/solver_compare.cpp`

- [ ] **Step 1: Create solver_pcg_jacobi.cpp**

Copy the lambda-space system assembly and PCG loop from `solver_pcg_geomg.cpp`. Remove ALL multigrid code (AMG hierarchy, V-cycle, restrict, prolongate). Replace the preconditioner with diagonal scaling:

```cpp
// Preconditioner: z[i] = r[i] / A_diag[i] (Jacobi)
for (int i = 0; i < n; i++)
    z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;
```

The file should be ~200 lines: system assembly + PCG loop + substep function. Self-contained, no shared code with pcg_geomg.

Function name: `solver_pcg_jacobi_substep`. Same signature as all other solvers.

The predict, force recovery, and velocity update sections are identical to pcg_geomg (copy them, don't import).

- [ ] **Step 2: Add declaration to solver_variants.h**

```cpp
// ── PCG + Jacobi Preconditioner (textbook, lambda-space) ──
void solver_pcg_jacobi_substep(SolverState& state, BondSystem& bonds,
                                float dt, int num_iterations,
                                SolverWorkers* workers, bool use_simd);
```

- [ ] **Step 3: Register in solver_variants.cpp**

```cpp
{
    VariantDef v;
    v.name = "pcg_jacobi";
    v.description = "PCG + Jacobi preconditioner, lambda-space (textbook PCG)";
    v.solver_fn = solver_pcg_jacobi_substep;
    v.experimental = false;
    register_variant(v);
}
```

- [ ] **Step 4: Add to CMakeLists.txt**

Add `src/variant/domains/solver_pcg_jacobi.cpp` to the variant library source list.

- [ ] **Step 5: Add to solver_compare.cpp**

Add benchmark entries for both scales:
```cpp
static void BM_Small_pcg_jacobi(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_small, solver_pcg_jacobi_substep);
}
static void BM_Large_pcg_jacobi(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_large, solver_pcg_jacobi_substep);
}
BENCHMARK(BM_Small_pcg_jacobi)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Large_pcg_jacobi)->Unit(benchmark::kMillisecond);
```

- [ ] **Step 6: Build and run**

```bash
cmake -B build/release -DCMAKE_BUILD_TYPE=Release -S .
cmake --build build/release --config Release --target solver_compare
build/release/tests/Release/solver_compare.exe --benchmark_repetitions=5
```

- [ ] **Step 7: Validate ordering**

Check results:
- PCG+Jacobi RMS must be <= baseline RMS (better or equal convergence)
- If PCG+Jacobi is SLOWER than baseline AND has worse RMS: PCG implementation is broken, stop
- If PCG+Jacobi is slower but has better RMS: expected (PCG overhead > GS at small scale, but should win at large scale)

Record numbers in a comparison table.

- [ ] **Step 8: Commit**

```bash
git add -A
git commit -m "feat: add PCG + Jacobi solver (textbook, lambda-space)

Validates that PCG helps over GS. Simplest global solver.
Benchmark results: [paste key numbers from step 7]"
```

---

### Task 5: Build PCG + AMG (lambda-space) solver

Our lambda-space formulation with proper Algebraic Multigrid (strength-of-connection coarsening) instead of geometric coarsening. Isolates the question: does AMG help over geometric MG?

**Files:**
- Create: `src/variant/domains/solver_pcg_amg.cpp`
- Modify: `src/variant/domains/solver_variants.h`
- Modify: `src/variant/domains/solver_variants.cpp`
- Modify: `CMakeLists.txt`
- Modify: `tests/solver_compare.cpp`

- [ ] **Step 1: Create solver_pcg_amg.cpp**

Copy lambda-space system assembly and PCG loop from `solver_pcg_geomg.cpp`. Replace the geometric aggregation (2x2x2 grid blocks) with strength-of-connection AMG:

1. **Strength of connection:** Bond b1 is strongly connected to bond b2 if `|G[b1,b2]| > 0.25 * max_offdiag(row b1)`
2. **Coarsening:** Classical Ruge-Stuben C/F splitting. Every F-point must be strongly connected to at least one C-point.
3. **Prolongation:** Direct interpolation from strong C-connections. Weight = `G[f,c] / sum_strong_C(G[f,c'])`.
4. **Galerkin coarse operator:** `A_c = P^T A P` (same as pcg_geomg, just different P).

Self-contained file, ~450 lines. Function name: `solver_pcg_amg_substep`.

- [ ] **Step 2-6: Same pattern as Task 4**

Register as `"pcg_amg"`, add to CMakeLists, add to solver_compare.

- [ ] **Step 7: Validate ordering**

Check:
- PCG+AMG RMS must be <= PCG+Jacobi RMS (AMG is a better preconditioner)
- PCG+AMG should be faster than PCG+Jacobi at large scale
- Compare PCG+AMG vs PCG+geoMG: which formulation wins? (uncertain, either result is valid)

- [ ] **Step 8: Commit with benchmark numbers**

---

### Task 6: Build MGPBD solver (Li 2025, position-space PD + AMG)

The actual paper. Follow Li et al. 2025 step by step. Position-space Projective Dynamics with AMG preconditioner.

**Prerequisites:**
- Read the MGPBD paper carefully. The reference code is at https://github.com/chunleili/mgpbd
- Understand the local-global split: local step (constraint projection), global step (PCG+AMG solve)
- The global system matrix is `M/h^2 + L` where L is the stiffness Laplacian. In PD, L depends only on rest topology (not current positions), so it can be pre-factorized.

**Files:**
- Create: `src/variant/domains/solver_mgpbd.cpp` (the REAL one this time)
- Modify: `src/variant/domains/solver_variants.h`
- Modify: `src/variant/domains/solver_variants.cpp`
- Modify: `CMakeLists.txt`
- Modify: `tests/solver_compare.cpp`

- [ ] **Step 1: Study the reference implementation**

Clone https://github.com/chunleili/mgpbd locally. Read the core solver loop. Identify:
- How the global system is assembled
- How AMG hierarchy is built (what coarsening strategy)
- How the local-global iteration works
- How many PCG iterations per local-global step

Document findings in a comment block at the top of the file.

- [ ] **Step 2: Create solver_mgpbd.cpp**

Implement the paper's algorithm. Self-contained, ~500 lines. Function name: `solver_mgpbd_substep`.

Key differences from our lambda-space solvers:
- Works in position space, not lambda space
- Uses Projective Dynamics local-global split
- Global system matrix `M/h^2 + L` is constant when topology doesn't change (pre-factorizable)
- AMG hierarchy built from position-space Laplacian, not lambda-space coupling

- [ ] **Step 3-6: Same pattern as Task 4**

Register as `"mgpbd"`, add to CMakeLists, add to solver_compare.
Also add `BENCHMARK_CAPTURE(BM_VariantRun, mgpbd, "mgpbd")` back to variant_bench.cpp
(it was removed during the rename in Task 1).

- [ ] **Step 7: Validate and compare**

Check against ALL previous solvers:
- MGPBD vs baseline: must be faster at large scale
- MGPBD vs PCG+Jacobi: must have lower RMS
- MGPBD vs PCG+geoMG: uncertain ordering, either result is valid
- MGPBD vs PCG+AMG: uncertain ordering, either result is valid
- If MGPBD is SLOWER than PCG+Jacobi: implementation is wrong, stop

Record the full comparison table. This determines which solver wins Tier 1.

- [ ] **Step 8: Commit with benchmark numbers**

---

## Phase 3: Correctness Gate

### Task 7: Build Benchmark 3 (converged correctness test)

Run all Tier 1 solvers through the full game loop with high iteration count. All must produce identical fragment counts.

**Files:**
- Create: `tests/solver_correctness.cpp` (doctest, not Google Benchmark)
- Modify: `tests/CMakeLists.txt`

- [ ] **Step 1: Create solver_correctness.cpp**

```cpp
// Converged Correctness Gate
// All solvers at 64 iterations must produce identical fragment counts.
// This is a PASS/FAIL test, not a speed test.

#include <doctest/doctest.h>
#include "variant/variant.h"
#include "variant/variant_runner.h"
#include "variant/domains/solver_variants.h"
#include "eval/scenario.h"
#include "eval/scenarios/register.h"

static RunRecord run_converged(const char* solver_name) {
    static bool init = false;
    if (!init) { register_all_scenarios(); register_solver_variants(); init = true; }

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    const VariantDef* variant = find_variant(solver_name);

    VariantDef local = *variant;
    static ConfigOverride hi_iter[] = {
        {"num_iterations", ConfigValue::make_int(64)},
    };
    local.overrides = hi_iter;
    local.override_count = 1;

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 300;

    return run_variant(local, vs);
}

TEST_CASE("converged correctness: all solvers agree on physics") {
    auto base = run_converged("baseline");
    REQUIRE(base.core.tests_pass);

    // Verify baseline actually converged (not just ran 64 iterations)
    // At 64 iterations on a 16-cell chain, GS should fully converge.
    // Constraint violation RMS < 1e-4 m (0.1mm) confirms convergence.
    CHECK(base.domain.constraint_rms < 1e-4f);
    MESSAGE("baseline converged: rms=", base.domain.constraint_rms);

    // Test each solver against baseline
    const char* solvers[] = {"warmstart", "pcg_jacobi", "pcg_geomg", "pcg_amg", "mgpbd"};
    for (const char* name : solvers) {
        if (!find_variant(name)) continue; // skip if not built yet

        SUBCASE(name) {
            auto rec = run_converged(name);
            REQUIRE(rec.core.tests_pass);
            // Must also be converged (not just agreeing by coincidence)
            CHECK(rec.domain.constraint_rms < 1e-4f);
            CHECK(rec.domain.fragment_count == base.domain.fragment_count);
            MESSAGE(name, ": ", rec.domain.fragment_count, " frags vs baseline ",
                    base.domain.fragment_count, ", rms=", rec.domain.constraint_rms);
        }
    }
}
```

- [ ] **Step 2: Add to tests/CMakeLists.txt**

```cmake
# ---- Solver correctness gate (converged physics agreement) ----
add_executable(solver_correctness
    test_main.cpp
    solver_correctness.cpp
)
target_link_libraries(solver_correctness PRIVATE
    variant eval mfd engine_core doctest::doctest
)
```

- [ ] **Step 3: Build and run**

```bash
cmake --build build/release --config Release --target solver_correctness
build/release/tests/Release/solver_correctness.exe
```

Expected: ALL solvers produce identical fragment counts at 64 iterations. Any failure = force recovery is broken in that solver.

- [ ] **Step 4: Commit**

```bash
git add tests/solver_correctness.cpp tests/CMakeLists.txt
git commit -m "feat: add converged correctness gate (all solvers must agree at 64 iters)"
```

---

## Phase 4: Tier 2 (ABD Orchestrated) — outline only

Depends on Tier 1 results and ABD being fixed. Detailed tasks will be written after Phase 3.

### Task 8: Fix ABD solver independently
- Fix rebuild cost (amortize, don't rebuild every bond break)
- Fix interface coupling (50% frag delta)
- Validate ABD against baseline at high iterations (Benchmark 3 equivalent)

### Task 9: Build Benchmark 2 harness
- Same direct harness as solver_compare.cpp
- Pre-classified ABD bulk vs crack band (fixed, same for all solvers)
- Each solver plugged in as crack band solver

### Task 10: Run all Tier 1 winners through Benchmark 2
- Every Tier 2 entry must beat its Tier 1 counterpart

---

## Phase 5: 2027 Architecture — outline only

Depends on Tier 2 results. Detailed tasks will be written after Phase 4.

### Task 11: Interface coupling design (math first, then code)
### Task 12: Fallback path implementation
### Task 13: Compose 5-piece orchestrator
### Task 14: Benchmark against best Tier 2 entry

Fallback validation: must trigger 0% on single-impact scenarios. Only explosions trigger it, for 1-3 frames max.
