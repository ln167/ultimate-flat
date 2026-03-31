# Variant Testing Framework -- Specification
## The canonical spec. One document. All other framework docs are historical.

---

## 1. What This Is

A system for rapidly producing and comparing N approaches to the same problem.
Two evaluators: machine (automated metrics) and human (visual judgment).
Domain-agnostic -- works for solver algorithms, animation techniques, particle
settings, force tuning, or anything else that can be run and observed.

---

## 2. Non-Negotiable Rule: Same Game Loop

**All variants execute through the real game's Simulation::step() loop.**
The variant system does NOT create a second runtime, a forked code path,
or a "test mode" simulation. A variant changes what happens at specific
dispatch points inside the existing loop (e.g. which solver substep function
is called), but the loop itself, the world state, and the rendering path
are the same code that runs the actual game.

Capture is extraction from that same run (snapshot positions/states per frame).
Replay grid is visualization-only (reads captures, renders them, no simulation).

This means:
- Variant A and Variant B both call `Simulation::step()` on the same `Simulation` object
- The only difference is which function gets called at the dispatch point
- If it doesn't work in the real game loop, it doesn't work period

---

## 3. Constraints

**C1 Fairness:** All variants run the exact same scenario, seed, timestep, and
input stream. Enforced by the framework, not by each variant.

**C2 Determinism:** Same variant + same seed + same binary = same visual output.
Cross-variant determinism is NOT required.

**C3 Throughput:** Run variants sequentially offline, capture results, then display
synchronized replay grid for comparison. Do NOT run 10 variants simultaneously.

**C4 Selection Bias:** Replay grid supports blind mode -- randomize panel order,
hide variant names. Reveal after human selects.

**C5 Metric Packs:** Shared core schema (time, memory, pass/fail) plus
domain-specific metric packs. Without packs, framework is too vague.

**C6 Keep/Reject Rules:** Explicit rules combining objective gates and human
votes. Per-domain, defined in the metric pack.

**C7 One Record:** All data for one run (machine metrics, profiler breakdown,
human eval, capture path) in ONE JSON file. No separate formats.

**C8 Scenario Sets:** An experiment tests against multiple scenarios, not just
one. Winner selection is based on the full set to avoid overfitting.

**C9 Migration Gates:** Old systems are deleted only after the new system
produces equivalent or better output on the same inputs. Explicit parity
checklist before deletion.

---

## 4. Core Concepts

```
Experiment
  "Compare 10 solver algorithms on 3 fracture scenarios"
  "Compare 20 dynamite force settings on 2 rock types"

  Has:
    - M Scenarios (test setups -- same set for all variants) [C8]
    - N Variants (different approaches)
    - 1 Metric Pack (domain-specific measurements)
    - Keep/Reject Rules

Scenario
  "A stone block on soil. Sledgehammer strikes at frame 10."

  Has:
    - Setup function (create world state)
    - Input stream (forces, events -- identical for all variants) [C1]
    - Seed [C2]
    - Frame count

Variant
  Changes what happens at a dispatch point inside the game loop [Rule 2].
  Two kinds:

  Function variant: replaces a function at a dispatch point.
    e.g. solver_substep -> solver_brick_substep

  Config variant: same functions, different parameters.
    e.g. substeps=20, iterations=2

Run
  One variant on one scenario. Produces ONE record [C7].

Comparison
  All runs for one experiment across all scenarios [C8].
  Table + replay grid + decision.
```

---

## 5. Master Flow

```
GAME ENGINE
  |
  |  Simulation::step(dt)                          [simulation.cpp]
  |    |
  |    |-- for each substep:
  |    |     |
  |    |     |-- apply sustained forces            [simulation.cpp:69-81]
  |    |     |
  |    |     |-- [DISPATCH: solver_substep]        <-- VARIANT INJECTION POINT
  |    |     |     |
  |    |     |     | solver_substep() contains ALL of:
  |    |     |     |   1. predict (gravity + integrate)
  |    |     |     |   2. lambda reset (memset)
  |    |     |     |   3. bond solve (N iterations x 6 colors parallel,
  |    |     |     |      or all-bonds serial if single-threaded)
  |    |     |     |   4. force recovery (|lambda| / dt^2)
  |    |     |     |   5. velocity update ((x - x_prev) / dt)
  |    |     |     |
  |    |     |     |-- baseline_substep()          (if variant = "baseline")
  |    |     |     |-- brick_substep()             (if variant = "packed_brick")
  |    |     |     |-- multigrid_substep()         (if variant = "multigrid")
  |    |     |     |-- etc.
  |    |     |
  |    |     |-- damage accumulation from bond forces
  |    |     |-- sync damage to grid (if any bonds broke)
  |    |     |-- connectivity scan (if bonds broke or topology dirty)
  |    |     |-- promote detached regions
  |    |     |-- rebuild bonds + solver if topology changed
  |    |     |-- step rigid bodies
  |    |     |-- demote landed entities
  |    |     |-- rebuild bonds + solver if demotions happened
  |    |
  |    |-- sync final damage to grid (after all substeps)
  |
  |
  |  Renderer draws frame             <-- same for all variants
  |  Capture system snapshots frame   <-- extracts from same state
  |
  v

VARIANT RUNNER (offline, sequential)
  |
  |  For each variant:
  |    For each scenario:
  |      1. Init world (same setup, same seed) [C1]
  |      2. Set dispatch point to this variant's function
  |      3. Run N frames through real game loop [Rule 2]
  |      4. Capture frame data each frame
  |      5. Collect machine metrics
  |      6. Save RunRecord JSON [C7]
  |
  v

COMPARISON
  |
  |-- CLI Table (machine metrics, fast feedback)
  |
  |-- Replay Grid (visual, synchronized panels) [C3]
  |     |
  |     |-- Blind mode: randomized panel order [C4]
  |     |-- Scrub: all panels at same frame
  |     |-- Human marks: GOOD / WRONG / SKIP
  |     |
  |     v
  |
  |-- Decision
  |     |
  |     |-- Auto-reject: tests fail, gates fail, NaN [C6]
  |     |-- Auto-keep: all gates pass + improvement + human GOOD
  |     |-- Human review: ambiguous cases
  |
  v

ITERATE (change code, run again)
```

---

## 6. Dispatch Points

A dispatch point is a function call inside the game loop that can be swapped.
The variant framework replaces the function at the dispatch point, not the loop.

Known dispatch points:

| Dispatch Point | Location | What Gets Swapped |
|---------------|----------|-------------------|
| solver_substep | simulation.cpp, inside step() substep loop | Which constraint solver runs |
| (future) animation_step | (future) | Which animation blending runs |
| (future) particle_step | (future) | Which particle system runs |

Each dispatch point has a typed function signature. NOT void*.

```cpp
// Dispatch point for solver substep.
// Type-safe: matches the exact signature of solver_substep() in solver.h.
using SolverDispatchFn = void(*)(
    SolverState& state,
    BondSystem& bonds,
    float dt,
    int num_iterations,
    SolverWorkers* workers,
    bool use_simd
);

// In Simulation (simulation.h):
SolverDispatchFn solver_dispatch = nullptr;  // set by variant runner
// If nullptr, use default (solver_substep from solver.cpp)

// In Simulation::step() substep loop (simulation.cpp):
if (solver_dispatch)
    solver_dispatch(solver_state, bonds, substep_dt,
                    config.num_iterations, solver_workers.get(),
                    config.use_simd);
else
    solver_substep(solver_state, bonds, substep_dt,
                   config.num_iterations, solver_workers.get(),
                   config.use_simd);
```

Each domain defines its own dispatch signature. The framework provides the
registration/selection mechanism but does NOT use void*.

### Dispatch Lifecycle

```
Simulation::init()
  solver_dispatch = nullptr          // always reset on init

Normal gameplay:
  step() checks: if solver_dispatch == nullptr, call solver_substep() (default)

Variant runner:
  sim.solver_dispatch = variant->fn  // set before running
  ... run frames ...
  sim.solver_dispatch = nullptr      // reset after run, before next variant

Unit tests:
  Tests that create Simulation directly get nullptr (default behavior).
  Tests NEVER see a variant dispatch unless they explicitly set one.
```

**Rules:**
- `solver_dispatch` is set ONLY by the variant runner, never by game code
- `solver_dispatch` is reset to nullptr in `Simulation::init()` and after each variant run
- If `solver_dispatch == nullptr`, the default `solver_substep()` is called
- No variant function pointer persists across init/reset boundaries

---

## 7. Config Overrides

Config overrides are typed, not float-only.

```cpp
// A config value can be int, float, bool, or enum (stored as int).
struct ConfigValue {
    enum Type { INT, FLOAT, BOOL } type;
    union {
        int as_int;
        float as_float;
        bool as_bool;
    };
};

struct ConfigOverride {
    const char* key;
    ConfigValue value;
};
```

Applied to SimConfig (simulation.h) before running. Current SimConfig fields:
  num_substeps (int), num_iterations (int), num_solver_threads (int),
  use_simd (bool), cell_size (float), grid_dim (int).

Fields like "warmstart" and "force" do NOT exist in SimConfig today.
They would need to be added to SimConfig or handled through a domain-specific
config extension. Config overrides can only target fields that exist.

```cpp
// Example overrides (targeting existing SimConfig fields):
{"num_substeps",   {.type = INT,   .as_int = 20}}
{"num_iterations", {.type = INT,   .as_int = 2}}
{"use_simd",       {.type = BOOL,  .as_bool = true}}

// Example overrides (require SimConfig extension):
{"warmstart",  {.type = BOOL,  .as_bool = true}}   // needs new field
{"force",      {.type = FLOAT, .as_float = 25000.0f}} // scenario-level, not config
```

---

## 8. Run Record (C7: One File)

```json
{
  "meta": {
    "framework_version": 1,
    "timestamp": "2026-03-27T12:00:00",
    "git_hash": "abc1234",
    "build_type": "Release",
    "experiment": "solver_comparison",
    "variant": "packed_brick",
    "scenario": "sledge_strike",
    "seed": 42
  },
  "config_overrides": [],
  "machine_metrics": {
    "core": {
      "total_ms": 134.5,
      "ms_per_frame": 1.12,
      "tests_pass": true,
      "gates_pass": true
    },
    "domain": {
      "bonds": 8109,
      "fragment_count": 123,
      "fragment_count_delta_pct": 0.0,
      "constraint_rms": 0.00012,
      "substep_us": 180.5
    },
    "profiler": {
      "predict_cycles": 12000,
      "bond_solve_cycles": 45000,
      "velocity_update_cycles": 11000
    }
  },
  "human_eval": {
    "verdict": "unreviewed",
    "tags": [],
    "notes": "",
    "blind_position": null
  },
  "capture_path": "captures/packed_brick_sledge_42.bin"
}
```

---

## 9. File Hierarchy

```
src/variant/
    variant.h             -- Experiment, Scenario, Variant, Run, ConfigValue, RunRecord
    variant_runner.h/cpp  -- Runs variants through real game loop, saves records
    variant_capture.h/cpp -- Frame capture (snapshot state) and replay (read back)
    dispatch.h            -- Dispatch point registration (type-safe per domain)

src/variant/domains/
    solver_variants.h/cpp -- Solver dispatch signature + all 10 solver variants
    solver_metrics.h/cpp  -- Solver metric pack (bonds, frags, constraint_rms, etc.)
    (future: animation_variants, particle_variants, etc.)

src/variant/viewer/
    replay_grid.h/cpp     -- Multi-panel synced replay viewer (SDL3 GPU + ImGui)

tests/
    variant_bench.cpp     -- Google Benchmark wrapper for all variants
    variant_test.cpp      -- Correctness gates per variant

tools/
    variant_compare.py    -- Reads RunRecords, prints comparison table
```

The variant system lives in `src/variant/`. Domain-specific code (solver variants,
animation variants) lives in `src/variant/domains/`. The solver algorithm .cpp files
(`solver_baseline.cpp`, `solver_brick.cpp`, etc.) also live here.

---

## 10. Simple Validation Experiments

Build the framework incrementally by making these work one at a time.

### Experiment 0: "Box falls under gravity"
- Scenarios: [single cell on 8^3 grid, no bonds]
- Variant A: config {substeps: 10}
- Variant B: config {substeps: 20}
- Variant C: config {substeps: 40}
- Proves: runner works, config overrides work, metrics collected, table printed.
- Visual: 3 panels showing a box falling.

### Experiment 1: "Two-cell spring"
- Scenarios: [two cells, one bond, pull apart]
- Variant A: baseline solver
- Variant B: warmstart (config {warmstart: true})
- Variant C: TGS (config {substeps: 40, iterations: 1})
- Proves: dispatch point swap works, different physics behavior visible.

### Experiment 2: "Solver comparison on fracture" [C8: multiple scenarios]
- Scenarios: [sledge_strike, pick_vs_sledge, stone_pickaxe_repeated]
- Variant A: baseline
- Variant B: active_index
- Proves: full pipeline with scenario set, fidelity comparison across scenarios.

### Experiment 3: "Parameter sweep"
- Scenarios: [stone block single strike]
- Variants: force = 10K, 20K, 30K, 40K, 50K (config overrides)
- Proves: config sweeps work, visual comparison in replay grid.

### Experiment 4: "Replay determinism" [validates C2]
- Scenario: sledge_strike, seed=42
- Variant: baseline only
- Run the same variant twice, capture frames both times
- Compare: frame-by-frame hash of captured cell positions must be identical
- Proves: same variant + same seed + same binary = same capture [C2]
- If this fails, all visual comparisons in the replay grid are unreliable.

### Experiment 5: "Blind panel roundtrip" [validates C4]
- Scenario: sledge_strike
- Variants: baseline, active_index, config {substeps: 20, iterations: 2}
- Run replay grid with blind mode ON
- Verify: panel order is randomized, variant names are hidden
- Human picks "best looking" without knowing which is which
- Reveal names after selection, record the mapping
- Run twice: verify panel order differs between runs (randomization works)
- Proves: blind mode works end-to-end [C4]

Build the framework incrementally by making these 6 experiments work one at a time.

---

## 11. Reuse From Engine

| Use | Source |
|-----|--------|
| Google Benchmark | Timing backbone |
| RDTSC Profiler | Cycle breakdown (add PROFILE_SCOPE to solver hot paths) |
| SDL3 GPU Renderer | Render replay grid panels |
| ImGui | Replay grid controls |
| Eval scenario defs | Reuse as variant scenarios |

---

## 12. Build Order

| Step | What | Proves |
|------|------|--------|
| 1 | `variant.h` -- types only | Compiles |
| 2 | `variant_runner` -- run one variant on one scenario | Experiment 0 works |
| 3 | Solver dispatch point in simulation.cpp + lifecycle rules | Variants swap the solver, nullptr = default |
| 4 | `solver_variants.cpp` -- register baseline + active_index | Two variants exist |
| 5 | `variant_bench.cpp` -- benchmark wrapper | Timed comparison |
| 6 | `variant_compare.py` -- table output | CLI comparison works |
| 7 | Experiments 1-2 pass | Multi-variant + multi-scenario |
| 8 | `variant_capture` -- frame snapshot | Captures saved to disk |
| 9 | Experiment 4 -- replay determinism | Same run twice = same capture hash [C2] |
| 10 | `replay_grid` -- multi-panel viewer | Visual comparison works |
| 11 | Experiment 5 -- blind panel roundtrip | Randomized order, hidden names [C4] |
| 12 | Experiment 3 -- parameter sweep | Config overrides + visual |
| 13 | Implement solver algorithms 2-10 | Full ladder |
| 14 | **Migration gate: verify parity with old systems** [C9] | Equivalent output |
| 15 | Delete old overlapping systems | Clean codebase |

Step 12 is explicit: before deleting test_performance.cpp, bench_tracker,
bench_compare.py, or run_benchmarks.sh, verify that the new system produces
equivalent or better measurements for the same inputs.

---

## 13. Integration Notes (Verified Against Codebase)

### InteractionZone
The simulation has a zone system (simulation.h) where physics only runs inside
a local region. Scenarios like sledge_strike use `activate_zone()` to generate
bonds only near the impact point. The variant dispatch point is INSIDE the
substep loop, which is INSIDE the zone-scoped physics. Variants don't need
to know about zones -- the zone scoping happens at the `init_solver_from_grid`
/ `generate_bonds` level (sets inv_mass=0 outside zone), which is orthogonal
to which solver substep function runs.

### Scenario Adapter
Existing eval scenarios (ScenarioDef in scenario.h) have: setup, tick (per-frame
input), evaluate, auto_gate, plus metadata (tags, category, capture settings).
The variant framework's Scenario concept is simpler (setup + input + seed + frames).
To reuse existing scenarios: wrap ScenarioDef, use its setup and tick callbacks,
ignore its evaluate/auto_gate (the variant framework has its own metric packs
and keep/reject rules).

### Tool Ownership (Decided in one-frame.md Section 12)
The eval runner and variant runner are ONE executable (mfd_eval.exe) with modes.
Not separate programs. The existing eval_main.cpp gains new flags:
--variant=X (single variant, interactive), --compare (multi-variant, automated),
--replay (multi-panel viewer), --blind (randomized panels).

See docs/one-frame.md Section 12 for the full mode specification.

---

## 14. What This Document Does NOT Cover

- Algorithm details (see `docs/solver-algorithms.md`)
- Academic references (see historical `docs/solver-architecture.md`)
- Measurement methodology (absorbed into this spec's runner + metrics)
- Specific baseline numbers (see historical `docs/solver-optimization-log.md`)
