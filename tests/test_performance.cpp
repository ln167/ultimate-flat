// =============================================================================
// Performance Benchmarks
//
// Separate from unit tests — measures wall-clock time, not correctness.
// Meaningful results require Release build.
// Build target: mfd_benchmarks
// =============================================================================
#include <doctest/doctest.h>
#include "test_helpers.h"
#include "mfd/simulation.h"
#include "mfd/materials.h"
#include "mfd/connectivity.h"
#include "mfd/bonds.h"
#include "mfd/bench_tracker.h"
#include "mfd/solver_parallel.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <vector>
#include <thread>

using Clock = std::chrono::high_resolution_clock;

static double ms_since(Clock::time_point start) {
    auto end = Clock::now();
    return std::chrono::duration<double, std::milli>(end - start).count();
}

// =============================================================================
// Perf 1: Frame Budget
// Run 100 frames of a moderately sized scene, report per-frame timing.
// Gate: p99 < 16ms (Release only — Debug will be much slower)
// =============================================================================
TEST_CASE("perf: frame budget") {
    SimConfig cfg;
    cfg.cell_size = 0.05f;
    cfg.grid_dim = 32;
    cfg.num_substeps = 10;

    Simulation sim;
    sim.init(cfg);

    // Fill a 16x8x16 stone block (grounded)
    for (int x = 4; x < 20; x++)
        for (int y = 0; y < 8; y++)
            for (int z = 4; z < 20; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    // Floating block that will promote
    for (int x = 22; x < 26; x++)
        for (int y = 10; y < 14; y++)
            for (int z = 22; z < 26; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    sim.rebuild_bonds();

    std::vector<double> frame_times;
    frame_times.reserve(100);

    for (int frame = 0; frame < 100; frame++) {
        auto start = Clock::now();
        sim.step(1.0f / 60.0f);
        frame_times.push_back(ms_since(start));
    }

    // Sort for percentile calculation
    std::vector<double> sorted = frame_times;
    std::sort(sorted.begin(), sorted.end());
    double avg = 0;
    for (double t : sorted) avg += t;
    avg /= sorted.size();
    double p99 = sorted[static_cast<int>(sorted.size() * 0.99)];
    double min_ms = sorted.front();
    double max_ms = sorted.back();

    ensure_test_results_dir();
    FILE* f = fopen("test_results/perf_frame.csv", "w");
    if (f) {
        fprintf(f, "frame,total_ms\n");
        for (int i = 0; i < (int)frame_times.size(); i++)
            fprintf(f, "%d,%.3f\n", i, frame_times[i]);
        fclose(f);
    }

    MESSAGE("Perf frame: avg=", avg, "ms p99=", p99, "ms min=", min_ms, "ms max=", max_ms, "ms");

#ifdef NDEBUG
    // Release build: p99 should be under 16ms
    CHECK(p99 < 16.0);
#else
    // Debug build: just report, don't gate
    MESSAGE("Debug build — skipping 16ms gate (avg=", avg, "ms)");
    WARN(p99 < 16.0);
#endif
}

// =============================================================================
// Perf 2: Solver Scaling
// Measure substep time at different grid sizes. Should scale roughly linearly
// with bond count.
// =============================================================================
TEST_CASE("perf: solver scaling") {
    struct ScalingPoint { int dim; int bond_count; double substep_ms; };
    std::vector<ScalingPoint> points;

    for (int block_dim : {4, 8, 12}) {
        int grid_dim = block_dim + 4;

        SimConfig cfg;
        cfg.cell_size = 0.05f;
        cfg.grid_dim = grid_dim;
        cfg.num_substeps = 1; // measure single substep

        Simulation sim;
        sim.init(cfg);

        for (int x = 2; x < 2 + block_dim; x++)
            for (int y = 0; y < block_dim; y++)
                for (int z = 2; z < 2 + block_dim; z++)
                    sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

        sim.rebuild_bonds();
        int bond_count = static_cast<int>(sim.bonds.count);

        // Warm up
        sim.step(1.0f / 60.0f);

        // Measure 20 substeps
        double total = 0;
        for (int i = 0; i < 20; i++) {
            auto start = Clock::now();
            sim.step(1.0f / 60.0f);
            total += ms_since(start);
        }

        points.push_back({block_dim, bond_count, total / 20.0});
    }

    ensure_test_results_dir();
    FILE* f = fopen("test_results/perf_solver.csv", "w");
    if (f) {
        fprintf(f, "block_dim,bond_count,substep_ms\n");
        for (auto& p : points)
            fprintf(f, "%d,%d,%.4f\n", p.dim, p.bond_count, p.substep_ms);
        fclose(f);
    }

    for (auto& p : points)
        MESSAGE("Solver scaling: dim=", p.dim, " bonds=", p.bond_count, " ms=", p.substep_ms);

    // Check roughly linear: 2x bonds should be ~2x time (within 3x to allow overhead)
    if (points.size() >= 2 && points[0].substep_ms > 0.001) {
        float bond_ratio = static_cast<float>(points.back().bond_count) / static_cast<float>(points[0].bond_count);
        float time_ratio = static_cast<float>(points.back().substep_ms) / static_cast<float>(points[0].substep_ms);
        MESSAGE("Solver scaling: bond_ratio=", bond_ratio, " time_ratio=", time_ratio);
        // Roughly linear: time_ratio should be within [bond_ratio*0.3, bond_ratio*3]
        CHECK(time_ratio < bond_ratio * 3.0f);
    }
}

// =============================================================================
// Perf 3: Connectivity Scaling
// Measure flood-fill time at different grid sizes. Should scale with active cells.
// =============================================================================
TEST_CASE("perf: connectivity scaling") {
    struct ScalingPoint { int cells; double scan_ms; };
    std::vector<ScalingPoint> points;

    for (int block_dim : {4, 8, 12}) {
        int grid_dim = block_dim + 4;
        VoxelGrid grid;
        grid.init(grid_dim, 0.05f);

        for (int x = 2; x < 2 + block_dim; x++)
            for (int y = 0; y < block_dim; y++)
                for (int z = 2; z < 2 + block_dim; z++)
                    grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

        BondSystem bonds;
        generate_bonds(bonds, grid);

        int cell_count = block_dim * block_dim * block_dim;

        // Warm up
        find_regions(grid, bonds);

        // Measure 50 scans
        double total = 0;
        for (int i = 0; i < 50; i++) {
            auto start = Clock::now();
            auto regions = find_regions(grid, bonds);
            total += ms_since(start);
        }

        points.push_back({cell_count, total / 50.0});
    }

    ensure_test_results_dir();
    FILE* f = fopen("test_results/perf_connectivity.csv", "w");
    if (f) {
        fprintf(f, "active_cells,scan_ms\n");
        for (auto& p : points)
            fprintf(f, "%d,%.4f\n", p.cells, p.scan_ms);
        fclose(f);
    }

    for (auto& p : points)
        MESSAGE("Connectivity scaling: cells=", p.cells, " ms=", p.scan_ms);

    // Check roughly linear
    if (points.size() >= 2 && points[0].scan_ms > 0.0001) {
        float cell_ratio = static_cast<float>(points.back().cells) / static_cast<float>(points[0].cells);
        float time_ratio = static_cast<float>(points.back().scan_ms) / static_cast<float>(points[0].scan_ms);
        MESSAGE("Connectivity scaling: cell_ratio=", cell_ratio, " time_ratio=", time_ratio);
        CHECK(time_ratio < cell_ratio * 3.0f);
    }
}

// =============================================================================
// Perf 4: Subsystem Breakdown
// Instrument each stage of the simulation step. Report percentage.
// Gate: no single subsystem > 50% of frame.
// =============================================================================
TEST_CASE("perf: subsystem breakdown") {
    SimConfig cfg;
    cfg.cell_size = 0.05f;
    cfg.grid_dim = 20;
    cfg.num_substeps = 10;

    Simulation sim;
    sim.init(cfg);

    // 10x10x10 stone block
    for (int x = 2; x < 12; x++)
        for (int y = 0; y < 10; y++)
            for (int z = 2; z < 12; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    // Floating block for entity physics
    for (int x = 14; x < 17; x++)
        for (int y = 8; y < 11; y++)
            for (int z = 14; z < 17; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    sim.rebuild_bonds();
    sim.step(1.0f / 60.0f); // promote floating block

    // Measure individual stages by timing parts
    // Since we can't instrument inside Simulation::step without modifying it,
    // we measure the main subsystems independently:

    // Stage 1: Bond generation
    double bond_gen_ms = 0;
    for (int i = 0; i < 10; i++) {
        BondSystem temp;
        auto start = Clock::now();
        generate_bonds(temp, sim.grid);
        bond_gen_ms += ms_since(start);
    }
    bond_gen_ms /= 10.0;

    // Stage 2: Solver substep
    SolverState temp_state;
    init_solver_from_grid(temp_state, sim.grid);
    BondSystem temp_bonds;
    generate_bonds(temp_bonds, sim.grid);

    double solver_ms = 0;
    for (int i = 0; i < 10; i++) {
        auto start = Clock::now();
        solver_substep(temp_state, temp_bonds, 1.0f / 600.0f);
        solver_ms += ms_since(start);
    }
    solver_ms /= 10.0;

    // Stage 3: Connectivity scan
    double connectivity_ms = 0;
    for (int i = 0; i < 10; i++) {
        auto start = Clock::now();
        find_regions(sim.grid, temp_bonds);
        connectivity_ms += ms_since(start);
    }
    connectivity_ms /= 10.0;

    // Stage 4: Rigid body step
    double rigid_ms = 0;
    ContactCache cache;
    std::vector<uint32_t> demote_list;
    for (int i = 0; i < 10; i++) {
        demote_list.clear();
        auto start = Clock::now();
        step_rigid_bodies(sim.entities, cache, 1.0f / 600.0f, demote_list, cfg.cell_size);
        rigid_ms += ms_since(start);
    }
    rigid_ms /= 10.0;

    // Full frame for comparison
    double full_ms = 0;
    for (int i = 0; i < 10; i++) {
        auto start = Clock::now();
        sim.step(1.0f / 60.0f);
        full_ms += ms_since(start);
    }
    full_ms /= 10.0;

    // Calculate percentages
    auto pct = [&](double v) { return (full_ms > 0) ? v / full_ms * 100.0 : 0.0; };

    ensure_test_results_dir();
    FILE* f = fopen("test_results/perf_breakdown.csv", "w");
    if (f) {
        fprintf(f, "stage,ms,pct\n");
        fprintf(f, "bond_generation,%.4f,%.1f\n", bond_gen_ms, pct(bond_gen_ms));
        fprintf(f, "solver_substep,%.4f,%.1f\n", solver_ms, pct(solver_ms));
        fprintf(f, "connectivity,%.4f,%.1f\n", connectivity_ms, pct(connectivity_ms));
        fprintf(f, "rigid_body,%.4f,%.1f\n", rigid_ms, pct(rigid_ms));
        fprintf(f, "full_frame,%.4f,100.0\n", full_ms);
        fclose(f);
    }

    MESSAGE("Breakdown: bonds=", bond_gen_ms, "ms solver=", solver_ms, "ms connectivity=", connectivity_ms, "ms rigid=", rigid_ms, "ms full=", full_ms, "ms");
    MESSAGE("Breakdown pct: bonds=", pct(bond_gen_ms), "% solver=", pct(solver_ms), "% connectivity=", pct(connectivity_ms), "% rigid=", pct(rigid_ms), "%");

    // No single measured subsystem should dominate (>50% of full frame)
    WARN(pct(bond_gen_ms) < 50.0);
    WARN(pct(solver_ms) < 50.0);
    WARN(pct(connectivity_ms) < 50.0);
    WARN(pct(rigid_ms) < 50.0);
}

// =============================================================================
// Lab Notebook Benchmark
//
// Records solver throughput metrics to the performance lab notebook.
// Run this multiple times — the lab_notebook.py tool takes the MINIMUM across runs.
//
// Usage: Run the mfd_benchmarks target (Release build recommended).
//        View results: python tools/lab_notebook.py
// =============================================================================
TEST_CASE("lab: solver throughput") {
    // Name is set via environment or defaults to "baseline_serial"
    const char* exp_name = std::getenv("BENCH_EXPERIMENT");
    const char* exp_desc = std::getenv("BENCH_DESCRIPTION");
    if (!exp_name) exp_name = "baseline_serial";
    if (!exp_desc) exp_desc = "Default serial solver, 4 iterations, no SIMD";

    BenchmarkRun run;
    run.begin(exp_name, exp_desc);

    // --- Config ---
    const char* env_block = std::getenv("BENCH_BLOCK_DIM");
    int block_dim = env_block ? std::atoi(env_block) : 12;
    int grid_dim = block_dim + 4;
    float cell_size = 0.05f;
    int num_substeps = 10;
    int num_iterations = 4;
    int num_threads = 1; // default: serial
    bool use_simd = false;

    // Override from env
    const char* env_threads = std::getenv("BENCH_THREADS");
    const char* env_iters = std::getenv("BENCH_ITERATIONS");
    const char* env_simd = std::getenv("BENCH_SIMD");
    if (env_threads) num_threads = std::atoi(env_threads);
    if (env_iters) num_iterations = std::atoi(env_iters);
    if (env_simd && std::string(env_simd) == "1") use_simd = true;

    run.set_config("block_dim", static_cast<double>(block_dim));
    run.set_config("grid_dim", static_cast<double>(grid_dim));
    run.set_config("cell_size", static_cast<double>(cell_size));
    run.set_config("num_substeps", static_cast<double>(num_substeps));
    run.set_config("num_iterations", static_cast<double>(num_iterations));
    run.set_config("num_threads", static_cast<double>(num_threads));
    run.set_config("use_simd", use_simd ? "true" : "false");

    // --- Setup ---
    SimConfig cfg;
    cfg.cell_size = cell_size;
    cfg.grid_dim = grid_dim;
    cfg.num_substeps = num_substeps;
    cfg.num_iterations = num_iterations;
    cfg.num_solver_threads = num_threads;
    cfg.use_simd = use_simd;

    Simulation sim;
    sim.init(cfg);

    // Fill a block_dim^3 stone block (grounded at y=0)
    for (int x = 2; x < 2 + block_dim; x++)
        for (int y = 0; y < block_dim; y++)
            for (int z = 2; z < 2 + block_dim; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    // Floating block for entity physics
    for (int x = grid_dim - 4; x < grid_dim - 1; x++)
        for (int y = 8; y < 11; y++)
            for (int z = grid_dim - 4; z < grid_dim - 1; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    sim.rebuild_bonds();
    int bond_count = static_cast<int>(sim.bonds.count);
    run.set_config("bond_count", static_cast<double>(bond_count));

    // Warmup
    sim.step(1.0f / 60.0f);

    // --- Measure full frame ---
    int num_frames = 50;
    std::vector<double> frame_times;
    frame_times.reserve(num_frames);

    for (int i = 0; i < num_frames; i++) {
        auto start = Clock::now();
        sim.step(1.0f / 60.0f);
        frame_times.push_back(ms_since(start));
    }

    std::sort(frame_times.begin(), frame_times.end());
    double frame_min = frame_times.front();
    double frame_avg = 0;
    for (double t : frame_times) frame_avg += t;
    frame_avg /= frame_times.size();
    double frame_p99 = frame_times[static_cast<int>(frame_times.size() * 0.99)];

    run.record("frame_min_ms", frame_min);
    run.record("frame_avg_ms", frame_avg);
    run.record("frame_p99_ms", frame_p99);

    // --- Measure isolated solver substep ---
    SolverState bench_state;
    init_solver_from_grid(bench_state, sim.grid);
    BondSystem bench_bonds;
    generate_bonds(bench_bonds, sim.grid);

    SolverWorkers* workers_ptr = sim.solver_workers.get();

    int num_substep_trials = 200;
    std::vector<double> substep_times;
    substep_times.reserve(num_substep_trials);

    for (int i = 0; i < num_substep_trials; i++) {
        auto start = Clock::now();
        solver_substep(bench_state, bench_bonds, 1.0f / 600.0f,
                       num_iterations, workers_ptr, use_simd);
        substep_times.push_back(ms_since(start));
    }

    std::sort(substep_times.begin(), substep_times.end());
    double substep_min = substep_times.front();
    double substep_avg = 0;
    for (double t : substep_times) substep_avg += t;
    substep_avg /= substep_times.size();

    run.record("substep_min_ms", substep_min);
    run.record("substep_avg_ms", substep_avg);

    // Throughput: bytes processed per second
    double bond_bytes = bond_count * 36.0; // ~36 bytes per bond (compliance+force+lambda+rest+yield+broken+cell_a+cell_b)
    double solver_bytes = bench_state.count * 40.0; // 10 floats per cell
    double total_bytes = bond_bytes + solver_bytes;
    double throughput_gbps = (total_bytes / (substep_min / 1000.0)) / (1024.0 * 1024.0 * 1024.0);
    run.record("throughput_gbps", throughput_gbps);
    run.record("bonds_per_ms", bond_count / substep_min);

    // --- Record ---
    run.save();

    MESSAGE("Lab notebook: experiment=", exp_name);
    MESSAGE("  frame: min=", frame_min, "ms avg=", frame_avg, "ms p99=", frame_p99, "ms");
    MESSAGE("  substep: min=", substep_min, "ms avg=", substep_avg, "ms");
    MESSAGE("  throughput: ", throughput_gbps, " GB/s, ", bond_count / substep_min, " bonds/ms");
}

