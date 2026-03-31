// Solver micro-benchmarks — Google Benchmark
// Isolates hot functions for iterative optimization measurement.
// See: docs/solver-benchmark-methodology.md
//
// Usage:
//   solver_bench.exe --benchmark_format=json --benchmark_out=results.json
//   solver_bench.exe --benchmark_filter="BM_BondSolve"

#include <benchmark/benchmark.h>
#include "mfd/simulation.h"
#include "mfd/bonds.h"
#include "mfd/solver.h"
#include "mfd/solver_parallel.h"
#include "mfd/connectivity.h"
#include "mfd/materials.h"
#include "mfd/interaction_zone.h"
#include <cstring>

// ── Helpers ──

// Fill a centered cube of stone in the grid and rebuild bonds.
static Simulation make_solid_sim(int grid_dim, float cell_size = 0.05f) {
    SimConfig cfg;
    cfg.cell_size = cell_size;
    cfg.grid_dim = grid_dim;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.num_solver_threads = 0;

    Simulation sim;
    sim.init(cfg);

    int margin = 2;
    for (int z = margin; z < grid_dim - margin; z++)
        for (int y = 0; y < grid_dim - margin; y++)
            for (int x = margin; x < grid_dim - margin; x++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    sim.rebuild_bonds();
    return sim;
}

// Fill grid + activate zone (for zone-scoped benchmarks)
static Simulation make_zone_sim(int grid_dim, int zone_radius) {
    SimConfig cfg;
    cfg.cell_size = 0.025f;
    cfg.grid_dim = grid_dim;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.num_solver_threads = 0;

    Simulation sim;
    sim.init(cfg);

    int margin = 8;
    for (int z = margin; z < grid_dim - margin; z++)
        for (int y = 1; y < grid_dim - margin; y++)
            for (int x = margin; x < grid_dim - margin; x++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    int center = grid_dim / 2;
    sim.activate_zone(center, grid_dim - margin - 1, center, zone_radius);
    return sim;
}

// ════════════════════════════════════════════════════════════════
// BM_BondSolveRange — THE critical inner loop
// ════════════════════════════════════════════════════════════════

static void BM_BondSolveRange(benchmark::State& state) {
    int dim = static_cast<int>(state.range(0));
    auto sim = make_solid_sim(dim);
    float dt = 1.0f / 600.0f; // substep dt
    float inv_dt2 = 1.0f / (dt * dt);

    // Pre-predict so positions are meaningful
    for (uint32_t i = 0; i < sim.solver_state.count; i++) {
        if (sim.solver_state.inv_mass[i] <= 0.0f) continue;
        sim.solver_state.vy[i] += -9.81f * dt;
        sim.solver_state.px[i] += sim.solver_state.vx[i] * dt;
        sim.solver_state.py[i] += sim.solver_state.vy[i] * dt;
        sim.solver_state.pz[i] += sim.solver_state.vz[i] * dt;
    }

    for (auto _ : state) {
        std::memset(sim.bonds.lambda.data(), 0, sim.bonds.count * sizeof(float));
        // Solve all bonds (one iteration, all colors serial)
        solver_substep(sim.solver_state, sim.bonds, dt, 1, nullptr, false);
    }

    state.SetItemsProcessed(state.iterations() * sim.bonds.count);
    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
    state.counters["ns/bond"] = benchmark::Counter(
        static_cast<double>(sim.bonds.count),
        benchmark::Counter::kIsIterationInvariantRate | benchmark::Counter::kInvert);
}

BENCHMARK(BM_BondSolveRange)->Arg(8)->Arg(12)->Arg(16)->Arg(24)->Arg(32)
    ->Unit(benchmark::kMicrosecond);

// ════════════════════════════════════════════════════════════════
// BM_SolverSubstep — full substep (predict + solve + velocity)
// ════════════════════════════════════════════════════════════════

static void BM_SolverSubstep(benchmark::State& state) {
    int dim = static_cast<int>(state.range(0));
    auto sim = make_solid_sim(dim);
    float dt = 1.0f / 600.0f;

    for (auto _ : state) {
        solver_substep(sim.solver_state, sim.bonds, dt, 4,
                       sim.solver_workers.get(), false);
    }

    state.SetItemsProcessed(state.iterations() * sim.bonds.count);
    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
    state.counters["cells"] = static_cast<double>(sim.solver_state.count);
}

BENCHMARK(BM_SolverSubstep)->Arg(8)->Arg(12)->Arg(16)->Arg(24)->Arg(32)
    ->Unit(benchmark::kMicrosecond);

// ════════════════════════════════════════════════════════════════
// BM_SolverSubstep_Zone — substep with zone scoping
// ════════════════════════════════════════════════════════════════

static void BM_SolverSubstep_Zone(benchmark::State& state) {
    int radius = static_cast<int>(state.range(0));
    auto sim = make_zone_sim(48, radius);
    float dt = 1.0f / 600.0f;

    for (auto _ : state) {
        solver_substep(sim.solver_state, sim.bonds, dt, 4,
                       sim.solver_workers.get(), false);
    }

    state.SetItemsProcessed(state.iterations() * sim.bonds.count);
    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
    state.counters["zone_radius"] = static_cast<double>(radius);
}

BENCHMARK(BM_SolverSubstep_Zone)->Arg(4)->Arg(6)->Arg(8)->Arg(12)->Arg(16)
    ->Unit(benchmark::kMicrosecond);

// ════════════════════════════════════════════════════════════════
// BM_GenerateBonds — bond generation from grid
// ════════════════════════════════════════════════════════════════

static void BM_GenerateBonds(benchmark::State& state) {
    int dim = static_cast<int>(state.range(0));
    auto sim = make_solid_sim(dim);

    for (auto _ : state) {
        generate_bonds(sim.bonds, sim.grid);
    }

    state.SetItemsProcessed(state.iterations() * sim.bonds.count);
    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
}

BENCHMARK(BM_GenerateBonds)->Arg(8)->Arg(16)->Arg(32)
    ->Unit(benchmark::kMicrosecond);

// ════════════════════════════════════════════════════════════════
// BM_GenerateBonds_Zone — bond generation with zone scoping
// ════════════════════════════════════════════════════════════════

static void BM_GenerateBonds_Zone(benchmark::State& state) {
    int radius = static_cast<int>(state.range(0));
    auto sim = make_zone_sim(48, radius);
    InteractionZone zone = InteractionZone::from_center(24, 32, 24, radius, 48);

    for (auto _ : state) {
        generate_bonds(sim.bonds, sim.grid, &zone);
    }

    state.SetItemsProcessed(state.iterations() * sim.bonds.count);
    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
}

BENCHMARK(BM_GenerateBonds_Zone)->Arg(4)->Arg(8)->Arg(16)
    ->Unit(benchmark::kMicrosecond);

// ════════════════════════════════════════════════════════════════
// BM_FindRegions — connectivity BFS (the heap-allocation hot spot)
// ════════════════════════════════════════════════════════════════

static void BM_FindRegions(benchmark::State& state) {
    int dim = static_cast<int>(state.range(0));
    auto sim = make_solid_sim(dim);

    for (auto _ : state) {
        auto regions = find_regions(sim.grid, sim.bonds);
        benchmark::DoNotOptimize(regions.size());
    }

    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
    uint32_t solid = 0;
    for (auto& c : sim.grid.cells)
        if (is_solid(static_cast<MaterialId>(c.material_id))) solid++;
    state.counters["solid_cells"] = static_cast<double>(solid);
}

BENCHMARK(BM_FindRegions)->Arg(8)->Arg(12)->Arg(16)->Arg(24)
    ->Unit(benchmark::kMicrosecond);

// ════════════════════════════════════════════════════════════════
// BM_FindRegions_Zone — connectivity with zone scoping
// ════════════════════════════════════════════════════════════════

static void BM_FindRegions_Zone(benchmark::State& state) {
    int radius = static_cast<int>(state.range(0));
    auto sim = make_zone_sim(48, radius);

    for (auto _ : state) {
        auto regions = find_regions(sim.grid, sim.bonds, sim.zone.get());
        benchmark::DoNotOptimize(regions.size());
    }

    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
}

BENCHMARK(BM_FindRegions_Zone)->Arg(4)->Arg(8)->Arg(16)
    ->Unit(benchmark::kMicrosecond);

// ════════════════════════════════════════════════════════════════
// BM_InitSolver — solver state initialization from grid
// ════════════════════════════════════════════════════════════════

static void BM_InitSolver(benchmark::State& state) {
    int dim = static_cast<int>(state.range(0));
    auto sim = make_solid_sim(dim);

    for (auto _ : state) {
        init_solver_from_grid(sim.solver_state, sim.grid);
    }

    state.counters["cells"] = static_cast<double>(dim * dim * dim);
}

BENCHMARK(BM_InitSolver)->Arg(16)->Arg(32)->Arg(48)
    ->Unit(benchmark::kMicrosecond);

// ════════════════════════════════════════════════════════════════
// BM_SimStep — full simulation step (the end-to-end metric)
// ════════════════════════════════════════════════════════════════

static void BM_SimStep(benchmark::State& state) {
    int dim = static_cast<int>(state.range(0));
    auto sim = make_solid_sim(dim);

    for (auto _ : state) {
        sim.step(1.0f / 60.0f);
        sim.events.clear();
    }

    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
    state.counters["entities"] = static_cast<double>(sim.entities.size());
}

BENCHMARK(BM_SimStep)->Arg(8)->Arg(12)->Arg(16)
    ->Unit(benchmark::kMillisecond);

// ════════════════════════════════════════════════════════════════
// BM_SimStep_Zone — full step with zone scoping
// ════════════════════════════════════════════════════════════════

static void BM_SimStep_Zone(benchmark::State& state) {
    int radius = static_cast<int>(state.range(0));
    auto sim = make_zone_sim(48, radius);

    for (auto _ : state) {
        sim.step(1.0f / 60.0f);
        sim.events.clear();
    }

    state.counters["bonds"] = static_cast<double>(sim.bonds.count);
    state.counters["entities"] = static_cast<double>(sim.entities.size());
}

BENCHMARK(BM_SimStep_Zone)->Arg(4)->Arg(8)->Arg(12)
    ->Unit(benchmark::kMillisecond);

// ════════════════════════════════════════════════════════════════

BENCHMARK_MAIN();
