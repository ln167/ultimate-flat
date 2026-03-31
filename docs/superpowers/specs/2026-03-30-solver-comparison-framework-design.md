# Solver Comparison Framework Design

Date: 2026-03-30

## Purpose

Establish a rigorous, fair benchmarking framework to compare XPBD solver algorithms,
validate each step toward the "2027" combined architecture (ABD + best solver + interface
coupling + fragment promotion + fallback), and ensure every optimization is a measured
improvement over the previous step.

The rest of the game's physics pipeline depends on choosing the right solver. Wrong
data here means wrong decisions everywhere downstream.

## The Problem

Current benchmarking is broken:
- Different solvers converge differently, breaking different bonds, creating different
  workloads, making speed comparisons invalid.
- No way to isolate solver speed from fracture physics feedback.
- Some solvers were labeled "faster" based on garbage comparisons.

## Solver Inventory

### Tier 1: Raw Solvers (ranked slowest to fastest expected)

| Expected rank | Solver | Follows paper? | Built? | Notes |
|---|---|---|---|---|
| 6 (slowest) | GS XPBD (baseline) | Yes -- Macklin 2016 | Yes | Reference for all comparisons |
| 5 | Warmstart GS | Yes -- standard technique | Yes | |
| 4 | PCG + Jacobi precond | Yes -- textbook PCG | No | Validates that PCG helps at all |
| 3 | Our PCG + geoMG | No -- our invention | Yes, unvalidated | Validates that MG helps over Jacobi |
| 2 | PCG + AMG (lambda-space) | No -- our formulation + AMG | No | Isolates geometric vs algebraic MG |
| 1 (fastest) | MGPBD (PD + AMG) | Yes -- Li 2025 | No | The published SOTA |

Ranks 1, 2, 3 have uncertain relative ordering -- they are different formulations.
Actual benchmark results determine the winner. All other orderings are expected to hold.

### Tier 2: Orchestrated (ABD bulk + solver on crack band)

Same solver list, each wrapped in an identical ABD orchestrator. The ABD layer classifies
cells into bulk (12 DOF) and crack band (per-cell bonds). Only the crack band solver differs.

| Expected rank | Solver | Built? |
|---|---|---|
| 6 (slowest) | ABD + GS crack band | No |
| 5 | ABD + Warmstart crack band | No |
| 4 | ABD + PCG+Jacobi crack band | No |
| 3 | ABD + our PCG+geoMG crack band | No |
| 2 | ABD + PCG+AMG (lambda-space) crack band | No |
| 1 (fastest) | ABD + MGPBD crack band | No |

Every Tier 2 entry must be faster than its Tier 1 counterpart (less work because ABD
skips bulk bonds). If not, ABD overhead is wrong.

### "2027" Architecture

Winner of Tier 2 + interface coupling + fragment promotion + fallback. Built after
Tier 1 and Tier 2 winners are established with data.

## Benchmarks

### Benchmark 1: Raw Solver Speed + Convergence (Tier 1)

Direct harness. No Simulation. No game loop.

**File:** `tests/solver_compare.cpp` (new, linked against `mfd` + Google Benchmark)

**Two test fixtures:**
- SmallBlock: 8x8x8 stone = 512 cells, ~1500 bonds. Tests overhead sensitivity.
- LargeZone: 16x16x16 stone = 4096 cells, ~12000 bonds. Tests algorithmic scaling.

**Setup (identical for every solver):**
1. Create VoxelGrid at target size, fill with stone
2. Call generate_bonds() to create bond system
3. Call init_solver_from_grid() to create solver state
4. Apply a fixed velocity to one face of the block (e.g., +x face cells get vy = -5 m/s,
   simulating a downward sledgehammer hit). Same cells, same velocity, every run.
5. Snapshot this state -- every solver starts from this exact snapshot

**Measurement per solver:**
1. Restore state from snapshot
2. Call solver_fn(state, bonds, dt, num_iterations, nullptr, false) for 10 substeps
3. Record: wall time (total for 10 substeps), constraint RMS (after final substep)
4. Bonds never break -- same workload every measurement

**Output:** Table: solver name, ms/10substeps (small), ms/10substeps (large), RMS (small), RMS (large)

### Benchmark 2: Orchestrated Speed (Tier 2)

Same direct harness as Benchmark 1, with ABD layer on top.

**When:** Built after all Tier 1 solvers pass Benchmark 1. Not before.

**Setup:**
1. Same SolverState + BondSystem as Benchmark 1 (same grids, same forces)
2. Pre-classify cells: impact zone + 2-hop neighbors = crack band. Everything else = ABD bulk.
3. Classification is fixed and identical for every solver. Not computed dynamically.

**Measurement per solver:**
1. Restore state from snapshot
2. Call ABD orchestrator with solver X as crack band solver
3. Record: wall time, constraint RMS
4. Same workload every time (no fracture, same ABD/band split)

**Prerequisite:** Current ABD has 50% frag delta and rebuild cost issues. Must be fixed
and validated independently before Benchmark 2 is meaningful.

### Benchmark 3: Converged Correctness Gate (PASS/FAIL)

Uses real game loop. Not a speed test.

**When:** After at least 3 Tier 1 solvers pass Benchmark 1.

**Setup:**
1. sledge_strike scenario, 300 frames, num_iterations = 64
2. Run each solver through full Simulation::step() (damage, connectivity, promotion)

**Measurement per solver:**
- Fragment count
- Bond count remaining
- Per-bond force distribution (max, mean)

**Pass condition:** All solvers produce identical fragment count and bond count.
If solver A gives 36 fragments and solver B gives 38 at 64 iterations, force recovery
is broken in one of them. Stop and fix.

**This is a gate, not a ranking.** A solver that fails Benchmark 3 cannot be used
regardless of Benchmark 1 speed.

## Build Order

### Phase 1: Benchmark 1 + Existing Solvers

1. Build Benchmark 1 harness (solver_compare.cpp)
2. Run existing solvers: baseline, warmstart, our PCG+geoMG
3. Record first real fair numbers

### Phase 2: New Tier 1 Solvers (one at a time)

4. Build PCG + Jacobi. Benchmark. Confirm it beats GS on RMS.
5. Build PCG + AMG lambda-space. Benchmark. Confirm it beats PCG+Jacobi.
6. Build MGPBD (PD + AMG) from Li 2025. Benchmark. Compare against ranks 3 and 5.

Each step: build, benchmark against everything below, confirm ordering holds.
If ordering is violated, stop and diagnose before continuing.

### Phase 3: Correctness Gate

7. Run Benchmark 3 with all Tier 1 solvers at 64 iterations
8. All must agree on physics. Fix any that don't.

### Phase 4: Tier 2

9. Fix ABD (independently validated)
10. Build Benchmark 2 harness
11. Run all Tier 1 winners through Benchmark 2
12. Each Tier 2 entry must beat its Tier 1 counterpart

### Phase 5: 2027 Architecture

13. Interface coupling (math design on paper first, then code)
14. Fallback path
15. Compose all 5 pieces
16. Benchmark against best Tier 2 entry on real game workloads

## Validation Rules

**At every step:**
- If a "better" solver is slower than a "worse" one (where ordering is certain): stop, diagnose, fix.
- If a Tier 2 entry is slower than its Tier 1 counterpart: ABD overhead is wrong, fix.
- If Benchmark 3 shows disagreement at high iterations: force recovery is broken, fix.
- No solver advances to the next phase until it passes the current phase.

**Fallback path rule:**
- Track fallback trigger rate across all test scenarios
- On single-impact scenarios (sledge_strike, mining): fallback must trigger 0% of frames
- If it triggers on normal gameplay, the band classification or ABD layer is wrong
- Only explosion scenarios should trigger fallback, and only for 1-3 frames (brief spike)
- The fallback is a safety net, not a crutch

## What This Design Does NOT Cover

- Material-specific solvers (MPM for mud, shallow water) -- deferred per user
- GPU solvers -- future axis, orthogonal to CPU algorithm comparison
- Multi-threading -- orthogonal backend axis, stacks under any solver winner
- AVX2 -- orthogonal backend axis, stacks under any solver winner
