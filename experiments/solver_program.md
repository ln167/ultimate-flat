# Solver Experiment Program
## Autoresearch-Style Iterative Optimization for MFD Bond Solver

Modeled after Karpathy's autoresearch: fixed evaluation budget, one canonical result
schema, narrow mutation surface, automatic keep/reject. The agent edits solver code
within defined boundaries; correctness gates prevent regressions; the ratchet only
moves forward.

---

## 0. Capability Matrix (What Can Be Measured Now)

| Metric | Available | Blocked On |
|--------|:---------:|------------|
| ms_per_frame (SimStep) | Yes | - |
| BM_SolverSubstep_Zone/* | Yes | - |
| BM_FindRegions_Zone/* | Yes | - |
| BM_GenerateBonds_Zone/* | Yes | - |
| Unit tests (82) | Yes | - |
| Eval gates (3) | Yes | - |
| fragment_count | Yes | - |
| fragment_count_delta_pct | Yes | - |
| constraint_rms | No | Need to add RMS bond violation metric to eval/bench |
| bond_solve_us (isolated) | No | Need isolated kernel benchmark in solver_bench.cpp |
| predict_us (isolated) | No | Same |
| velocity_update_us (isolated) | No | Same |
| connectivity_us (isolated) | No | Same |
| energy_drift | No | Need energy computation in eval scenarios |
| momentum_drift | No | Need momentum tracking |
| band_cells / rigid_clusters | No | Need hybrid solver (experiment #9+) |
| same_variant_repeatable | No | Need 5x repeat runner script |
| .asm vectorization counts | Yes* | Build with /FAs (flag is in CMake, needs rebuild) |

**Experiments #0-#4 can run with Phase 0 metrics only.** Phase 1 instrumentation should
be added before experiment #5 (warmstart) where convergence quality becomes the question.
Phase 2 metrics only matter for experiments #9-#10 (hybrid).

---

## 1. Technique Families (Bounded Axes)

Each experiment selects ONE value from each axis. Not every combination is tested --
only the milestone combos defined in Section 5.

### Domain Representation
| ID | Description |
|----|-------------|
| `full_grid` | Current: solver operates on global grid indices (110K cells for 48^3) |
| `active_index` | Add `active_cells[]`; predict/velocity iterate active cells only |
| `packed_bricks` | 8^3 dense bricks with structured local indexing + occupancy mask |
| `packed_bricks_hybrid` | Bricks + rigid cluster DOF reduction for non-deforming regions |

### Bond Representation
| ID | Description |
|----|-------------|
| `edge_list` | Current: explicit cell_a/cell_b per bond, sorted by color |
| `edge_list_hotcold` | Same edge list but hot (lambda/compliance/broken) split from cold (yield/force) |
| `lattice_interior` | Interior bonds implicit by local stride; boundary bonds explicit |

### Solver Core
| ID | Description |
|----|-------------|
| `gs6` | Current: 6-color Gauss-Seidel, 4 iterations per substep |
| `gs6_warmstart` | Same but persist lambdas between frames (no memset) |
| `tgs_gs6` | TGS-style: sweep substep/iteration tradeoff (e.g. 20x2, 40x1) |
| `mg_gs6` | Matrix-free geometric multigrid with GS smoother |
| `hybrid_rigid_band` | Full DOFs near crack band, rigid clusters elsewhere |

### SIMD Mode
| ID | Description |
|----|-------------|
| `scalar` | Current: no intrinsics, compiler auto-vectorization only |
| `avx2` | Explicit AVX2 intrinsics for bond solve kernel |

### Connectivity Mode
| ID | Description |
|----|-------------|
| `vec_of_vecs` | Current: vector<vector<uint32_t>> adjacency |
| `flat_csr` | Compressed Sparse Row: two flat arrays, zero inner heap allocations |

---

## 2. Milestone Experiments (Research Ladder)

Run in this order. Each builds on the previous where marked with (+).

| # | Experiment ID | Domain | Bonds | Solver | SIMD | Conn | Notes |
|---|--------------|--------|-------|--------|------|------|-------|
| 0 | `control_full_grid` | full_grid | edge_list | gs6 | scalar | vec_of_vecs | Baseline. Do not modify. |
| 1 | `active_index_only` | active_index | edge_list | gs6 | scalar | vec_of_vecs | Isolate scan removal |
| 2 | `packed_bricks_positions` | packed_bricks | edge_list | gs6 | scalar | vec_of_vecs | Isolate packed state |
| 3 | `packed_bricks_lattice_interior` | packed_bricks | lattice_interior | gs6 | scalar | vec_of_vecs | Isolate implicit bonds |
| 4 | (+) `_hotcold` | packed_bricks | lattice_interior | gs6 | scalar | vec_of_vecs | + hot/cold split |
| 5 | (+) `_warmstart` | packed_bricks | lattice_interior | gs6_warmstart | scalar | vec_of_vecs | + lambda persistence |
| 6 | (+) `_tgs` | packed_bricks | lattice_interior | tgs_gs6 | scalar | vec_of_vecs | + substep/iter sweep |
| 7 | (+) `_avx2` | packed_bricks | lattice_interior | tgs_gs6 | avx2 | vec_of_vecs | + explicit SIMD |
| 8 | `packed_bricks_mg` | packed_bricks | lattice_interior | mg_gs6 | scalar | flat_csr | Multigrid leap |
| 9 | `hybrid_rigid_band_v0` | packed_bricks_hybrid | lattice_interior | hybrid_rigid_band | scalar | flat_csr | Reduced DOF |
| 10 | (+) `_mg` | packed_bricks_hybrid | lattice_interior | hybrid_rigid_band | scalar | flat_csr | + multigrid on band |

---

## 3. Scenarios

### Short Suite (every experiment, target < 3 minutes total)

| Scenario | Description | Tests |
|----------|-------------|-------|
| `zone_sparse_impact` | Small active band (~500 cells), mostly static. Best case for active indexing. | BM_SolverSubstep_Zone/4, /8 |
| `single_crack_tip` | Local advancing fracture. 1 strike, 60 frames. Tests crack propagation fidelity. | src/eval/scenarios/solver_research.cpp |
| `detached_rigid_chunk` | Large fragment separates, moves rigidly. Best case for rigid cluster reduction. | src/eval/scenarios/solver_research.cpp |
| `unit_tests` | All 82 doctest cases, 392 assertions. | mfd_tests.exe |
| `eval_gates` | 3 eval scenarios: pick_vs_sledge, sledge_strike, stone_pickaxe_repeated. | mfd_eval --headless |

### Full Suite (only for candidates that pass short suite)

| Scenario | Description |
|----------|-------------|
| All short suite scenarios | |
| `full_solver_bench` | Complete solver_bench.exe at all scales |
| `far_flight_reimpact` | Chunk flies far, impacts surface. Tests domain teardown/rebuild. |
| `rubble_failcase` | Highly shattered scene (~500 fragments). Worst case for hybrid; must degrade gracefully. |
| `large_uniform_deformation` | Broad active region (32^3). Best case for multigrid. |
| `determinism_check` | Same binary, same seed, same config: same fragment count across 5 runs. |
| `stability_long` | 1000 frames continuous. No NaN, no energy blowup, no entity count explosion. |

---

## 4. Metrics (Per-Run Record)

Every experiment run logs a JSON record with these fields:

### Configuration
```json
{
  "experiment_id": "packed_bricks_lattice_interior_v1",
  "git_hash": "abc1234",
  "timestamp": "2026-03-28T10:00:00",
  "domain_mode": "packed_bricks",
  "bond_mode": "lattice_interior",
  "solver_mode": "gs6",
  "simd_mode": "scalar",
  "connectivity_mode": "vec_of_vecs",
  "substeps": 10,
  "iterations": 4
}
```

### Performance --Phase 0 (Available Now)
These metrics can be measured today without new instrumentation:
```json
{
  "ms_per_frame": 2.34,
  "microbench": {
    "BM_SolverSubstep_Zone_4": 120.5,
    "BM_SolverSubstep_Zone_8": 185.3,
    "BM_SolverSubstep_Zone_16": 410.2,
    "BM_FindRegions_Zone_8": 802.18,
    "BM_GenerateBonds_Zone_8": 208.58,
    "BM_SimStep_Zone_8": 0.80
  }
}
```

### Performance --Phase 1 (Requires New Instrumentation)
Isolated solver-stage timings. Blocked until isolated kernel benchmarks are added
to solver_bench.cpp (see solver-benchmark-methodology.md "What's Missing"):
```json
{
  "bond_solve_us": null,
  "predict_us": null,
  "velocity_update_us": null,
  "connectivity_us": null,
  "force_recovery_us": null
}
```

### Solver State --Phase 2 (Hybrid Experiments Only)
Only populated for experiments using `packed_bricks_hybrid` domain mode:
```json
{
  "band_cells": 216,
  "rigid_clusters": 5,
  "full_dofs": 3240,
  "reduced_dofs": 678,
  "effective_dofs": 678,
  "dof_reduction_ratio": 4.78,
  "interface_bonds": 180
}
```

### Fidelity
```json
{
  "constraint_rms": 0.00012,
  "constraint_max": 0.0034,
  "fragment_count": 127,
  "fragment_count_delta_pct": 0.0,
  "energy_drift": 0.02,
  "momentum_drift": 0.001,
  "same_variant_repeatable": true,
  "unit_tests_pass": 82,
  "eval_gates_pass": 3
}
```
Note: `fragment_count_delta_pct` is the canonical fidelity metric. Computed as:
`abs(experiment_frags - control_frags) / control_frags * 100`. This is the ONLY
fragment-level comparison used in keep/reject decisions.

Note: `same_variant_repeatable` means the same binary with the same seed produces
the same fragment count across 5 runs. This is NOT cross-variant bit-identity
(different SIMD modes, threading configs, or /fp:fast may produce different floats).

### Primary Score
```
score = ms_per_frame_reduction_pct
        - 100 * (constraint_rms > threshold)
        - 100 * (fragment_count_delta_pct > 20)
        - 1000 * (!unit_tests_pass || !eval_gates_pass)
```

Negative score = automatic reject. Positive score = candidate for full suite.

---

## 5. Keep/Reject Rules

### Noise Floor Baseline
Before using keep/reject thresholds, run the control experiment short suite 5 times
and record variance. The keep/reject thresholds must exceed the noise floor.

### Automatic REJECT (non-negotiable)
- Any unit test failure (82/82 required)
- Any eval gate failure (3/3 required)
- NaN in any solver state
- Entity count > 500 (blowup detection)
- `fragment_count_delta_pct` > 20% from control on same scenario+seed
- Same-variant repeatability failure (different results across 5 runs of same binary+seed)

### Automatic KEEP
- All gates pass AND ms_per_frame improves beyond noise floor AND constraint_rms does not increase > 2x

### Human Review Required
- Fidelity trade: faster but constraint_rms increased
- `fragment_count_delta_pct` > 5% but <= 20%
- New failure mode in full suite that wasn't in short suite

### Determinism Policy
- **Same-variant**: same binary, same seed, same config must produce same fragment count
  across 5 runs. Float differences from thread scheduling are acceptable if fragment
  topology is identical.
- **Cross-variant**: different SIMD modes, threading configs, or /fp:fast settings are NOT
  required to be bit-identical. Compare fragment_count_delta_pct instead.

### Hybrid Fallback Requirement
For experiments using `hybrid_rigid_band` solver mode: if `band_cells / active_cells`
exceeds 0.8 (80% of cells are in the deforming band), the solver MUST fall back to
packed explicit mode rather than forcing a bad rigid decomposition. The hybrid is only
valuable when it achieves meaningful DOF reduction.

---

## 6. Allowed Mutation Surface

### Files the optimizer MAY modify
- `src/mfd/solver.cpp` --solver substep, predict, velocity, bond solve
- `src/mfd/solver.h` --SolverState struct, function signatures
- `src/mfd/solver_parallel.cpp` --dispatch mechanism
- `src/mfd/bonds.cpp` --bond generation, layout
- `src/mfd/bonds.h` --BondSystem struct
- `src/mfd/connectivity.cpp` --region finding algorithm
- `src/mfd/simulation.cpp` --step() loop orchestration
- `src/mfd/simulation.h` --Simulation struct, config
- `src/mfd/interaction_zone.h` --zone definition
- `tests/solver_bench.cpp` --add benchmarks for new techniques

### Files the optimizer MUST NOT modify
- `tests/test_*.cpp` --unit tests are the correctness ground truth
- `src/eval/scenarios/tool_material.cpp` --eval scenarios are the fidelity ground truth
- `src/mfd/materials.h` --material definitions are physics ground truth
- `src/mfd/damage.h/.cpp` --damage model is physics ground truth
- `engine/` --engine code is upstream, not ours to change

### New files the optimizer MAY create
- `src/mfd/solver_brick.h/.cpp` --packed brick solver
- `src/mfd/solver_hybrid.h/.cpp` --hybrid rigid-band solver
- `src/mfd/rigid_cluster.h/.cpp` --rigid cluster detection/management
- `src/mfd/deform_band.h/.cpp` --damage band classification

### Scenario Ownership
Eval scenarios in `src/eval/scenarios/tool_material.cpp` are IMMUTABLE fidelity ground
truth. The optimizer MUST NOT modify them.

Research-only benchmark scenarios (zone_sparse_impact, single_crack_tip, detached_rigid_chunk,
far_flight_reimpact, rubble_failcase, large_uniform_deformation) go in a SEPARATE location:
- `src/eval/scenarios/solver_research.cpp` --new file, optimizer MAY create and modify
- These scenarios are for performance comparison only, not fidelity gating
- Eval gates still come from the immutable tool_material.cpp scenarios

---

## 7. Experiment Manifest Format

Each experiment is defined as a JSON file in `experiments/`:

```json
{
  "experiment_id": "packed_bricks_lattice_interior_v1",
  "parent": "packed_bricks_positions_v1",
  "description": "Add implicit interior bonds with lattice-native strides",
  "hypothesis": "Interior bond solve should become sequential streaming, reducing bond solve time",
  "expected_direction": "BM_SolverSubstep_Zone times decrease",
  "domain_mode": "packed_bricks",
  "bond_mode": "lattice_interior",
  "solver_mode": "gs6",
  "simd_mode": "scalar",
  "connectivity_mode": "vec_of_vecs",
  "substeps": 10,
  "iterations": 4,
  "benchmark_suite": "short",
  "status": "pending"
}
```

After running, the result file is written alongside:
```
experiments/packed_bricks_lattice_interior_v1.json        (manifest)
experiments/packed_bricks_lattice_interior_v1_result.json  (metrics)
```

---

## 8. Comparison Table Format

The optimization log should contain Pareto comparisons:

```
| Experiment | ms/frame | Band Cells | Rigid Clusters | DOF Reduction | RMS Error | Frag Match |
|------------|----------|------------|----------------|---------------|-----------|------------|
| control    | 8.13     | -          | -              | 1.0x          | baseline  | baseline   |
| active_idx | ???      | -          | -              | 1.0x          | ???       | ???        |
| packed     | ???      | -          | -              | 1.0x          | ???       | ???        |
| lattice    | ???      | -          | -              | 1.0x          | ???       | ???        |
| mg         | ???      | -          | -              | 1.0x          | ???       | ???        |
| hybrid_v0  | ???      | ???        | ???            | ???x          | ???       | ???        |
| hybrid_mg  | ???      | ???        | ???            | ???x          | ???       | ???        |
```

The question is not "which is fastest." It is: "does the solver buy large DOF reduction
in the common sparse-fracture regime without changing fracture outcomes unacceptably?"

---

## 9. The Hybrid Rigid-Band Architecture (Technique #9-10)

### What It Is
Most of a fractured voxel body is rigid or near-rigid. Only crack tips and recent
damage zones need per-cell resolution. The hybrid solver:

1. Classifies cells into a **deforming band** (near cracks) and **rigid clusters** (everywhere else)
2. Reduces rigid clusters to 6 DOF (3 translation + 3 rotation) instead of 3N positional DOFs
3. Solves the mixed system: full XPBD on the band, rigid-body update on clusters
4. Interface bonds couple band cells to rigid cluster surfaces

### State Space
Full solver: x in R^(3N) for N active cells.
Hybrid solver: y = [x_B, q_1, q_2, ..., q_m] where:
- x_B in R^(3|B|) = full positions for band cells
- q_k in R^6 = rigid coordinates (translation + rotation) for each cluster

For cell i inside rigid cluster k:
  x_i(q_k) = t_k + R_k * r_i
where r_i is the rest-space offset from cluster COM.

### DOF Reduction Example
- 1000 active cells, 200 in deforming band, 800 in 5 rigid clusters
- Full: 3000 DOF
- Hybrid: 600 (band) + 30 (5 clusters x 6) = 630 DOF
- Reduction: 4.8x

### Classification Rule
A cell is in the deforming band if ANY of:
- Within k bond-hops of a broken bond (k=2 or 3)
- Adjacent to a cell with damage > threshold
- Near a current impact/contact region
- Recently transitioned (was rigid, force applied)

Everything else is eligible for rigid clustering. Connected components outside
the band become rigid cluster candidates.

### Spectral Criterion (The Math)
For each connected component C outside the band, decompose displacement u into
rigid (u_rigid) and non-rigid (u_perp) parts:
  ||u_perp||_M / ||u||_M < epsilon_r
If the non-rigid energy is small, collapse to rigid. In practice, approximate
this by checking max bond strain within the cluster against a threshold.

### Interface Bonds
Bonds connecting a band cell to a rigid cluster cell are "interface bonds."
The cluster cell's position is x_i(q_k) = t_k + R_k * r_i.
The bond constraint becomes a function of both x_B and q_k.
Linearize per substep: delta_x_i = delta_t_k + delta_omega_k x r_i.

---

## 10. Initial Milestone Set

Run these first, in order:

1. `control_full_grid` --reference
2. `active_index_only` --scan removal
3. `packed_bricks_positions` --packed state
4. `packed_bricks_lattice_interior` --implicit bonds
5. `packed_bricks_lattice_interior_hotcold` --footprint reduction
6. `packed_bricks_lattice_interior_hotcold_warmstart` --temporal coherence
7. `packed_bricks_lattice_interior_hotcold_tgs` --substep/iteration sweep
8. `packed_bricks_lattice_interior_hotcold_tgs_avx2` --SIMD
9. `packed_bricks_mg` --multigrid
10. `hybrid_rigid_band_v0` --reduced DOF

This separates implementation wins, layout wins, solver-formulation wins,
and reduced-DOF wins into independently measurable steps.
