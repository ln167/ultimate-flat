---
name: compare
description: "Use when the user wants to compare N approaches to the same problem. Solver algorithms, animation techniques, parameter sweeps, force tuning, particle settings — anything that can be run and measured. Triggers on: 'compare', 'A/B test', 'which is better', 'try N variants', 'experiment', 'sweep'. This skill guides setting up an ExperimentDef, running variants through the real game loop, and presenting results."
user_invocable: true
---

# Compare Skill — Variant A/B/N Testing

## What This Does

Sets up and runs a comparison experiment using the variant testing framework.
The framework runs N approaches to the same problem through the **real game loop**
(not a test harness), collects metrics, and presents a comparison table.

## Dispatch Domains

Each domain has a typed dispatch hook in the game loop (docs/one-frame.md):

| Domain | Hook | Phase | Signature | Status |
|--------|------|-------|-----------|--------|
| **Solver** | `solver_substep` | 3 (Simulation) | `void(SolverState&, BondSystem&, float, int, SolverWorkers*, bool)` | Implemented |
| **Animation** | `animation_step` | 4 (Events) | `void(float dt)` | Not yet built |
| **Particles** | `particle_event` | 4 (Events) | `void(const SimEvent&)` | Not yet built |
| **AI** | `ai_update` | 5 (Late Update) | `void(const WorldState&, float dt)` | Not yet built |

For domains not yet built, this skill helps scaffold the dispatch hook + variant implementations.

## Workflow

### Step 1: Identify the domain and what's being compared

Ask: what dispatch hook does this use? If it's solver, the infrastructure exists.
If it's a new domain (animation, particles), we need to:
- Add the dispatch hook to the appropriate phase in simulation.h or the game loop
- Define the typed function signature
- Register variants

### Step 2: Define scenarios

A scenario = a specific test setup that all variants run against.
Reuse existing eval scenarios when possible (src/eval/scenarios/).

```cpp
VariantScenario vs;
vs.name = "sledge_strike";        // descriptive name
vs.source = find_scenario("sledge_strike"); // existing eval scenario
vs.seed = 42;                     // deterministic
vs.frames = 120;                  // how long to run
```

For new scenarios, create a ScenarioDef with setup() and tick() callbacks.

### Step 3: Define variants

Two kinds:

**Function variant** — swaps the dispatch function:
```cpp
VariantDef v;
v.name = "my_algorithm";
v.solver_fn = my_solver_substep;  // replaces default at dispatch point
```

**Config variant** — same function, different parameters:
```cpp
static ConfigOverride overrides[] = {
    {"num_substeps", ConfigValue::make_int(20)},
    {"num_iterations", ConfigValue::make_int(2)},
};
VariantDef v;
v.name = "tgs_20x2";
v.overrides = overrides;
v.override_count = 2;
```

### Step 4: Run the experiment

```cpp
ExperimentDef exp;
exp.name = "my_comparison";
exp.scenarios = scenarios;
exp.scenario_count = 1;
exp.variants = variants;
exp.variant_count = 3;
exp.repetitions = 5;  // statistical significance

auto records = run_experiment(exp);
print_comparison_table(records);
```

Or via CLI:
```
mfd_eval --compare --scenario sledge_strike --frames 120
```

### Step 5: Interpret results

The comparison table shows:
- **ms/frame** — wall-clock cost (lower = faster)
- **bonds** — active constraint count
- **frags** — fragment count (physical plausibility check)
- **rms** — constraint residual (solver convergence quality)
- **speedup** — relative to baseline (>1.0 = faster)

**Red flags:**
- Fragment count differs by >20% from baseline → physics divergence
- RMS much higher than baseline → solver not converging
- 0 bonds or 0 frags → variant is broken (fallback or early abort)

## Existing Solver Variants

### Production (parity-verified):
- `baseline` — Default XPBD with active cell index
- `warmstart` — Lambdas persist across substeps
- `tgs_20x2` — 20 substeps x 2 iterations
- `tgs_40x1` — 40 substeps x 1 iteration
- `avx2` — AVX2 SIMD bond solve (scalar fallback on non-AVX2)

### Experimental (labeled PROTOTYPE/PLACEHOLDER):
- `packed_brick` — 8x8x8 dense bricks (per-substep allocation, slow)
- `multigrid_placeholder` — Extra GS iterations, NOT real multigrid
- `hybrid_rigid` — Rigid-deforming decomposition (falls back when no bonds)

## Key Files

| File | Purpose |
|------|---------|
| `src/variant/variant.h` | Core types (VariantDef, ExperimentDef, RunRecord) |
| `src/variant/variant_runner.h/.cpp` | Runs variants through real game loop |
| `src/variant/variant_compare.h/.cpp` | Comparison table + JSON output |
| `src/variant/domains/solver_variants.h/.cpp` | Solver variant registration |
| `docs/variant-framework-spec.md` | Full spec (constraints, flow, build order) |
| `docs/one-frame.md` | Frame phases and dispatch hooks |

## Adding a New Domain

To compare approaches for a new domain (e.g., animation):

1. **Add dispatch hook** to the game loop at the appropriate phase
2. **Define typed signature**: `using AnimationDispatchFn = void(*)(float dt);`
3. **Add member to Simulation or World**: `AnimationDispatchFn animation_dispatch = nullptr;`
4. **Create variant implementations** in `src/variant/domains/animation_variants.cpp`
5. **Register variants** with typed function pointers
6. **Create scenarios** that exercise the animation system
7. **Run via** `run_experiment()` or extend `--compare` CLI

## Rules

- ALL variants run through the **real game loop** (Rule 2 from variant-framework-spec.md)
- Dispatch hooks are **typed function pointers**, never void*
- Dispatch is set **only by the variant runner**, never by game code
- Dispatch resets to **nullptr** after each run (lifecycle rule)
- Compare **fragment count delta** to detect physics divergence, not just timing
- **5 repetitions minimum** for statistical claims (C6 from spec)
