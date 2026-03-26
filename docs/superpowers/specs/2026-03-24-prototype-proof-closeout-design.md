# MFD Prototype Proof Closeout — Design Spec

## Goal

Close out all 12 deferred proof ledger items so the MFD prototype has a complete, machine-verified proof that every design claim either passes or has a measured WARN with documented root cause. After this, the prototype is done and the next phase (playable game infrastructure) can begin on solid ground.

## Current State

- 66 tests, 355 assertions, 0 failures
- 35/48 proof ledger rows PASS, 1 WARN (C1 placeholder), 12 DEFERRED
- 28 artifact files in test_results/

## What's Deferred and Why

| # | Claim | Blocked By |
|---|-------|------------|
| 1 | Determinism replay | No world-state hash utility |
| 2 | C1-global: bulk response convergence | Test redesign needed (old C1 was wrong framing) |
| 3 | C1-local: chipping efficiency | Test redesign needed |
| 4 | Scene 1: carve isolates region | No programmatic scene driver |
| 5 | Scene 1: promoted entity properties | No programmatic scene driver |
| 6 | Scene 1: stack stable after placement | No programmatic scene driver |
| 7 | Scene 1: impact demotes correct entity | No programmatic scene driver |
| 8 | Scene 2: scripted replay | No programmatic scene driver |
| 9 | Perf: frame budget | Needs Release build + timing harness |
| 10 | Perf: solver scaling | Needs Release build + timing harness |
| 11 | Perf: connectivity scaling | Needs Release build + timing harness |
| 12 | Perf: subsystem breakdown | Needs Release build + timing harness |

## Architecture Decisions

### No scripted input replay system

Scene tests will call simulation APIs directly: `chisel()`, `apply_force()`, `step()`, `promote_region()`, `demote_entity()`. This exercises the exact same physics code as the interactive loop but without SDL, rendering, or input handling. Zero infrastructure overhead. Fast compilation (no SDL link needed for tests).

### Performance tests in a separate executable

Perf tests need Release build and measure wall-clock time, not correctness. They go in `tests/test_performance.cpp` but build as a separate target `mfd_benchmarks` so unit tests stay fast. Uses `std::chrono::high_resolution_clock` for timing (portable, sufficient for ms-level measurement).

### C1 tests will likely WARN, not PASS

C1-global tests the bulk response convergence of single-iteration XPBD. We already know this has a resolution-dependent convergence issue. The test will produce real measured data and WARN. This is expected — the proof ledger gets a number, not a blank. C1-local may pass if total removed mass is resolution-stable even when fragment sizes differ.

### World-state hash is a utility, not infrastructure

A simple FNV-1a hash over all grid cells + entity positions. ~20 lines. Lives in a test helper, not in production code.

## Components

### 1. World State Hash (`tests/test_helpers.h`)

```
uint64_t hash_world_state(const Simulation& sim)
```

FNV-1a over: all grid cells (material_id, damage), all entity positions (bitcast float→uint32), all bond broken flags. Deterministic if the simulation is deterministic.

### 2. Determinism Test (`tests/test_determinism.cpp`)

One test: build a small scene (16^3 grid, stone block + floating piece), run 300 frames with chisel/force events at fixed frames, hash world state, repeat 3x, compare hashes. Uses a small grid for speed.

Artifact: `test_results/determinism_seed_0.json` with 3 hashes and match result.

### 3. C1-global Test (`tests/test_calibration.cpp`)

Replace the placeholder with real C1-global: uniform distributed load across the ENTIRE top surface (not localized), ramp gradually, measure total force at first break and cumulative work (sum of per-cell-force * displacement per frame). Compare at 0.05m and 0.025m resolution.

Artifact: `test_results/c1_global.csv` with cell_size, peak_total_force, work_to_failure.

Gate: within 20%. Expected: WARN due to XPBD convergence.

### 4. C1-local Test (`tests/test_calibration.cpp`)

Apply same impulse energy to a single surface cell. Run until no more bonds are breaking. Count detached cells, compute removed mass. Compare at two resolutions.

Artifact: `test_results/c1_local.csv` with cell_size, impact_energy, removed_mass, fragment_count.

Gate: removed mass within 30%. This may PASS because total energy dissipation should be resolution-stable even if fragment granularity differs.

### 5. Scene 1 Programmatic Replay (`tests/test_scenes.cpp`)

Four checkpoints in one TEST_CASE with doctest SUBCASEs:

**checkpoint_detach:** Build scene 1 grid (stone outcrop). Chisel a ring of cells to isolate a 3x3x3 region. Step simulation. Assert: region count increased by 1, detached region has 27 cells.

**checkpoint_promote:** After detach, find the promoted entity. Assert: mass = 27 * 0.05^3 * 2500 = 0.844 kg, material = STONE, cell_count = 27.

**checkpoint_stack:** Create two entities, position them as a stack, settle for 2 seconds. Assert: no entity drift > 5mm.

**checkpoint_impact:** Strike the top entity with high-velocity entity. Assert: struck entity demoted, non-struck entity survives.

Artifacts: `test_results/scene1_detach.json`, `scene1_promote.json`, `scene1_stack.json`, `scene1_impact.json`.

### 6. Scene 2 Programmatic Replay (`tests/test_scenes.cpp`)

Build scene 2 (4 stacked blocks + boulder). Let settle 60 frames. Boulder impacts. Run 120 more frames. Assert: at least 1 entity demoted, stack disrupted.

Artifact: `test_results/scene2_replay.json`.

### 7. Performance Benchmarks (`tests/test_performance.cpp`)

Separate CMake target `mfd_benchmarks`. Uses `std::chrono` for timing.

**frame_budget:** Run 100 frames of Scene 1, measure total time per frame. Report p99.

**solver_scaling:** Build grids of 8^3, 16^3, 32^3. Measure substep time. Assert roughly linear.

**connectivity_scaling:** Same grids. Measure flood-fill time. Assert roughly linear.

**subsystem_breakdown:** Instrument each stage of Simulation::step() with timing. Report percentages.

Artifacts: `test_results/perf_frame.csv`, `perf_solver.csv`, `perf_connectivity.csv`, `perf_breakdown.csv`.

Note: Performance gates (p99 < 16ms) apply to Release build only. Debug build is ~20x slower.

## File Changes

| File | Action |
|------|--------|
| `tests/test_helpers.h` | CREATE: hash_world_state utility |
| `tests/test_determinism.cpp` | CREATE: 1 test |
| `tests/test_calibration.cpp` | MODIFY: replace C1 placeholder with C1-global + C1-local |
| `tests/test_scenes.cpp` | CREATE: 5 scene replay tests |
| `tests/test_performance.cpp` | CREATE: 4 perf benchmark tests |
| `tests/CMakeLists.txt` | MODIFY: add new test files, add mfd_benchmarks target |
| `docs/proof-ledger.md` | MODIFY: fill remaining 12 Result cells |

## Success Criteria

After this work:
- 48/48 proof ledger rows have measured results (PASS, WARN, or measured FAIL with documented root cause)
- All artifacts exist in test_results/
- Unit test suite still passes (66+ tests)
- Release build compiles and benchmarks produce timing data
- No new FAIL results — only PASS or documented WARN

## What This Does NOT Include

- Fixing the XPBD convergence issue (C1-global will WARN — that's solver work for next phase)
- Any game infrastructure (streaming, player, rendering, terrain)
- Any changes to production MFD code — this is purely test/validation work
