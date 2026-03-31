// Solver comparison benchmark — fair, fixed-workload harness
// Bypasses the game loop entirely: VoxelGrid + BondSystem + SolverState directly.
// No fracture, no damage, no connectivity scan. Pure solver comparison.
//
// See: docs/superpowers/specs/2026-03-30-solver-comparison-framework-design.md
//
// Usage:
//   solver_compare.exe --benchmark_repetitions=3
//   solver_compare.exe --benchmark_filter="BM_Large"

#include <benchmark/benchmark.h>
#include "mfd/simulation.h"        // VoxelGrid, SimConfig (grid.init needs it)
#include "mfd/bonds.h"
#include "mfd/solver.h"            // solver_substep, SolverState, init_solver_from_grid
#include "mfd/materials.h"         // MAT_STONE, CELL_ACTIVE
#include "variant/domains/solver_variants.h"   // solver_warmstart_substep, solver_pcg_geomg_substep
#include "variant/domains/solver_metrics.h"    // compute_constraint_violation_rms
#include <cstring>
#include <vector>
#include <cassert>

// ════════════════════════════════════════════════════════════════
// SolverSnapshot — capture and restore the mutable solver state
// Saves only the vectors the solver modifies. On restore, vectors are
// same size so assignment is effectively memcpy (no allocation).
// ════════════════════════════════════════════════════════════════

struct SolverSnapshot {
    // SolverState fields modified by solver_substep
    std::vector<float>    px, py, pz;
    std::vector<float>    prev_px, prev_py, prev_pz;
    std::vector<float>    vx, vy, vz;
    std::vector<float>    inv_mass;
    std::vector<uint32_t> active_cells;
    uint32_t              active_count = 0;
    uint32_t              count        = 0;

    // BondSystem fields modified by solver_substep
    std::vector<float>   lambda;
    std::vector<float>   force;
    std::vector<uint8_t> broken;
    uint32_t             topology_version = 0;

    void capture(const SolverState& state, const BondSystem& bonds) {
        px         = state.px;
        py         = state.py;
        pz         = state.pz;
        prev_px    = state.prev_px;
        prev_py    = state.prev_py;
        prev_pz    = state.prev_pz;
        vx         = state.vx;
        vy         = state.vy;
        vz         = state.vz;
        inv_mass   = state.inv_mass;
        active_cells  = state.active_cells;
        active_count  = state.active_count;
        count         = state.count;

        lambda           = bonds.lambda;
        force            = bonds.force;
        broken           = bonds.broken;
        topology_version = bonds.topology_version;
    }

    void restore(SolverState& state, BondSystem& bonds) const {
        state.px         = px;
        state.py         = py;
        state.pz         = pz;
        state.prev_px    = prev_px;
        state.prev_py    = prev_py;
        state.prev_pz    = prev_pz;
        state.vx         = vx;
        state.vy         = vy;
        state.vz         = vz;
        state.inv_mass   = inv_mass;
        state.active_cells  = active_cells;
        state.active_count  = active_count;
        state.count         = count;

        bonds.lambda           = lambda;
        bonds.force            = force;
        bonds.broken           = broken;
        bonds.topology_version = topology_version;
    }
};

// ════════════════════════════════════════════════════════════════
// TestFixture — per-scale setup, holds the snapshot
// ════════════════════════════════════════════════════════════════

struct TestFixture {
    VoxelGrid   grid;
    BondSystem  bonds;
    SolverState state;
    SolverSnapshot snapshot;

    void setup(int grid_dim) {
        // Init grid
        grid.init(grid_dim, 0.05f);

        // Fill interior stone (leave a 1-cell air border all around)
        // Pin layer: y=1 (static base). Fill body: y=1..grid_dim-2.
        for (int z = 1; z < grid_dim - 1; z++)
            for (int y = 1; y < grid_dim - 1; y++)
                for (int x = 1; x < grid_dim - 1; x++)
                    grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

        // Generate bonds and init solver
        generate_bonds(bonds, grid);
        init_solver_from_grid(state, grid);

        // Pin bottom layer (y=1): set inv_mass=0 for static base
        for (int z = 1; z < grid_dim - 1; z++)
            for (int x = 1; x < grid_dim - 1; x++) {
                uint32_t idx = static_cast<uint32_t>(grid.index(x, 1, z));
                state.inv_mass[idx] = 0.0f;
            }

        // Rebuild active_cells to exclude static (inv_mass==0) cells
        state.active_cells.clear();
        for (uint32_t i = 0; i < state.count; i++) {
            if (state.inv_mass[i] > 0.0f)
                state.active_cells.push_back(i);
        }
        state.active_count = static_cast<uint32_t>(state.active_cells.size());

        // Apply downward velocity to top face (y = grid_dim - 2)
        for (int z = 1; z < grid_dim - 1; z++)
            for (int x = 1; x < grid_dim - 1; x++) {
                uint32_t idx = static_cast<uint32_t>(grid.index(x, grid_dim - 2, z));
                if (state.inv_mass[idx] > 0.0f)
                    state.vy[idx] = -5.0f;
            }

        // Assign a unique topology_version per fixture so solver variants with
        // static caches (e.g. pcg_geomg) always rebuild when switching fixtures.
        // topology_version=0 is the default; use grid_dim as a unique sentinel.
        bonds.topology_version = static_cast<uint32_t>(grid_dim);

        // Snapshot the initial state
        snapshot.capture(state, bonds);
    }
};

// ════════════════════════════════════════════════════════════════
// Global fixtures — allocated once, reused across all benchmarks
// ════════════════════════════════════════════════════════════════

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

// ════════════════════════════════════════════════════════════════
// run_solver_bench — per-iteration: restore, run 10 substeps, measure
// ════════════════════════════════════════════════════════════════

static constexpr int   kNumSubsteps = 10;
static constexpr float kDt          = 1.0f / 600.0f;  // substep dt
static constexpr int   kNumIter     = 4;

using SolverFn = void(*)(SolverState&, BondSystem&, float, int, SolverWorkers*, bool);

static void run_solver_bench(benchmark::State& bstate,
                             TestFixture*      fixture,
                             SolverFn          solver_fn) {
    ensure_fixtures();

    double total_rms = 0.0;
    int    rms_count = 0;

    for (auto _ : bstate) {
        // Restore to identical initial state every iteration
        fixture->snapshot.restore(fixture->state, fixture->bonds);

        // Run fixed workload: 10 substeps
        for (int s = 0; s < kNumSubsteps; s++) {
            solver_fn(fixture->state, fixture->bonds, kDt, kNumIter, nullptr, false);
        }

        // Assert no bonds broke — this is a pure solver comparison, not fracture
        for (uint32_t b = 0; b < fixture->bonds.count; b++) {
            assert(fixture->bonds.broken[b] == 0 && "Bond broke during solver_compare — lower velocity or increase yield");
        }

        // Measure constraint violation RMS after the 10 substeps
        float rms = compute_constraint_violation_rms(fixture->state, fixture->bonds);
        total_rms += static_cast<double>(rms);
        rms_count++;

        benchmark::DoNotOptimize(rms);
    }

    // Report average RMS violation across all iterations
    if (rms_count > 0) {
        bstate.counters["rms_violation"] = benchmark::Counter(
            total_rms / static_cast<double>(rms_count));
    }
    bstate.counters["bonds"]       = static_cast<double>(fixture->bonds.count);
    bstate.counters["cells"]       = static_cast<double>(fixture->state.count);
    bstate.counters["active_cells"]= static_cast<double>(fixture->state.active_count);
}

// ════════════════════════════════════════════════════════════════
// Benchmark entries — small scale (8x8x8)
// ════════════════════════════════════════════════════════════════

static void BM_Small_baseline(benchmark::State& state) {
    ensure_fixtures();
    run_solver_bench(state, g_small, solver_substep);
}

static void BM_Small_warmstart(benchmark::State& state) {
    ensure_fixtures();
    run_solver_bench(state, g_small, solver_warmstart_substep);
}

static void BM_Small_pcg_jacobi(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_small, solver_pcg_jacobi_substep);
}

static void BM_Small_pcg_amg(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_small, solver_pcg_amg_substep);
}

static void BM_Small_pcg_geomg(benchmark::State& state) {
    ensure_fixtures();
    run_solver_bench(state, g_small, solver_pcg_geomg_substep);
}

// ════════════════════════════════════════════════════════════════
// Benchmark entries — large scale (16x16x16)
// ════════════════════════════════════════════════════════════════

static void BM_Large_baseline(benchmark::State& state) {
    ensure_fixtures();
    run_solver_bench(state, g_large, solver_substep);
}

static void BM_Large_warmstart(benchmark::State& state) {
    ensure_fixtures();
    run_solver_bench(state, g_large, solver_warmstart_substep);
}

static void BM_Large_pcg_jacobi(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_large, solver_pcg_jacobi_substep);
}

static void BM_Large_pcg_amg(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_large, solver_pcg_amg_substep);
}

static void BM_Large_pcg_geomg(benchmark::State& state) {
    ensure_fixtures();
    run_solver_bench(state, g_large, solver_pcg_geomg_substep);
}

static void BM_Small_mgpbd(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_small, solver_mgpbd_substep);
}
static void BM_Large_mgpbd(benchmark::State& bm) {
    ensure_fixtures();
    run_solver_bench(bm, g_large, solver_mgpbd_substep);
}

// ════════════════════════════════════════════════════════════════
// Additional Tier 1 solvers (completing full comparison matrix)
// ════════════════════════════════════════════════════════════════

static void BM_Small_avx2(benchmark::State& s)         { ensure_fixtures(); run_solver_bench(s, g_small, solver_avx2_substep); }
static void BM_Small_chebyshev(benchmark::State& s)     { ensure_fixtures(); run_solver_bench(s, g_small, solver_chebyshev_substep); }
static void BM_Small_multigrid(benchmark::State& s)     { ensure_fixtures(); run_solver_bench(s, g_small, solver_multigrid_substep); }
static void BM_Small_hybrid(benchmark::State& s)        { ensure_fixtures(); run_solver_bench(s, g_small, solver_hybrid_substep); }
static void BM_Small_abd(benchmark::State& s)           { ensure_fixtures(); run_solver_bench(s, g_small, solver_abd_substep); }
static void BM_Small_brick(benchmark::State& s)         { ensure_fixtures(); run_solver_bench(s, g_small, solver_brick_substep); }

static void BM_Large_avx2(benchmark::State& s)         { ensure_fixtures(); run_solver_bench(s, g_large, solver_avx2_substep); }
static void BM_Large_chebyshev(benchmark::State& s)     { ensure_fixtures(); run_solver_bench(s, g_large, solver_chebyshev_substep); }
static void BM_Large_multigrid(benchmark::State& s)     { ensure_fixtures(); run_solver_bench(s, g_large, solver_multigrid_substep); }
static void BM_Large_hybrid(benchmark::State& s)        { ensure_fixtures(); run_solver_bench(s, g_large, solver_hybrid_substep); }
static void BM_Large_abd(benchmark::State& s)           { ensure_fixtures(); run_solver_bench(s, g_large, solver_abd_substep); }
static void BM_Large_brick(benchmark::State& s)         { ensure_fixtures(); run_solver_bench(s, g_large, solver_brick_substep); }

// ════════════════════════════════════════════════════════════════
// Register ALL Tier 1 benchmarks — complete comparison matrix
// ════════════════════════════════════════════════════════════════

// --- Small scale (8x8x8 = 512 cells) ---
BENCHMARK(BM_Small_baseline)   ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Small_avx2)       ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Small_warmstart)  ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Small_chebyshev)  ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Small_multigrid)  ->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Small_hybrid)     ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Small_abd)        ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Small_brick)      ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Small_pcg_jacobi) ->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Small_pcg_amg)    ->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Small_pcg_geomg)  ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Small_mgpbd)      ->Unit(benchmark::kMillisecond);

// --- Large scale (16x16x16 = 4096 cells) ---
BENCHMARK(BM_Large_baseline)   ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Large_avx2)       ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Large_warmstart)  ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Large_chebyshev)  ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Large_multigrid)  ->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Large_hybrid)     ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Large_abd)        ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Large_brick)      ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Large_pcg_jacobi) ->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Large_pcg_amg)    ->Unit(benchmark::kMillisecond);
BENCHMARK(BM_Large_pcg_geomg)  ->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_Large_mgpbd)      ->Unit(benchmark::kMillisecond);

BENCHMARK_MAIN();
