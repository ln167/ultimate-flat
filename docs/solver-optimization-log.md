# Solver Optimization Log
## All numbers from measured artifacts only

Baseline JSON: `test_results/bench_baselines/baseline_2026-03-27.json`
Benchmark binary: `tests/solver_bench.cpp`

---

## Baseline: 2026-03-27

**Git state:** Working tree, post-InteractionZone + connectivity gating
**CPU:** 24 logical, 4392 MHz, 48KB L1D, 1MB L2, 32MB L3 (Intel P-core class)
**Compiler:** MSVC 19.44, /O2, Release
**Tests:** 82/82 PASS, 392 assertions. 3/3 eval gates PASS.

### Measured Times (cpu_time from Google Benchmark, single repetition)

**BM_BondSolveRange** (calls full solver_substep with 1 iteration, serial -- NOT isolated kernel):

| Grid | Bonds | cpu_time (us) |
|------|-------|:-------------:|
| 8^3 | 224 | 1.48 |
| 12^3 | 1,696 | 9.63 |
| 16^3 | 5,568 | 29.30 |
| 24^3 | 25,120 | 136.72 |
| 32^3 | 68,096 | 376.99 |

**BM_SolverSubstep** (full substep, 4 iterations, parallel):

| Grid | Bonds | Cells | cpu_time (us) |
|------|-------|-------|:-------------:|
| 8^3 | 224 | 512 | 515.63 |
| 12^3 | 1,696 | 1,728 | 732.10 |
| 16^3 | 5,568 | 4,096 | 802.18 |
| 24^3 | 25,120 | 13,824 | 983.10 |
| 32^3 | 68,096 | 32,768 | 1,220.70 |

**BM_SolverSubstep_Zone** (full substep on 48^3 grid with zone, 4 iterations, parallel):

| Zone r | Bonds | cpu_time (us) |
|--------|-------|:-------------:|
| 4 | 1,305 | 836.68 |
| 6 | 3,731 | 836.68 |
| 8 | 8,109 | 983.10 |
| 12 | 25,025 | 1,000.98 |
| 16 | 51,136 | 962.18 |

**Observation:** Zone substep time is near-flat from 1.3K bonds (837us) to 25K bonds
(1001us). Non-bond overhead dominates at small bond counts. The exact breakdown is not
known -- requires isolated kernel benchmarks or hardware counter profiling.

**BM_GenerateBonds:**

| Grid | Bonds | cpu_time (us) |
|------|-------|:-------------:|
| 8^3 | 224 | 3.63 |
| 16^3 | 5,568 | 92.48 |
| 32^3 | 68,096 | 1,395.09 |

**BM_FindRegions:**

| Grid | Bonds | cpu_time (us) |
|------|-------|:-------------:|
| 8^3 | 224 | 16.04 |
| 12^3 | 1,696 | 102.54 |
| 16^3 | 5,568 | 334.82 |
| 24^3 | 25,120 | 1,317.77 |

**BM_FindRegions_Zone:**

| Zone r | Bonds | cpu_time (us) |
|--------|-------|:-------------:|
| 4 | 1,305 | 481.41 |
| 8 | 8,109 | 802.18 |
| 16 | 51,136 | 3,138.95 |

**BM_InitSolver:**

| Grid | Cells | cpu_time (us) |
|------|-------|:-------------:|
| 16^3 | 4,096 | 13.11 |
| 32^3 | 32,768 | 112.30 |
| 48^3 | 110,592 | 397.69 |

**BM_SimStep** (full sim.step(), 10 substeps):

| Grid | Bonds | cpu_time (ms) |
|------|-------|:-------------:|
| 8^3 | 224 | 5.31 |
| 12^3 | 1,696 | 7.81 |
| 16^3 | 5,568 | 8.13 |

**BM_SimStep_Zone** (note: bonds=0 after first iteration because zone collapses):

| Zone r | cpu_time (ms) |
|--------|:-------------:|
| 4 | 0.84 |
| 8 | 0.80 |
| 12 | 0.84 |

---

## Optimization #1: [NEXT --Active Cell Index]

**Hypothesis:** Adding `active_cells[]` to SolverState and iterating only active cells
in predict/velocity loops should reduce BM_SolverSubstep_Zone times. The near-flat
zone substep times across bond counts suggest non-bond overhead dominates --if that
overhead is the full-grid cell scan, active indexing should reduce it.

**Expected direction:** BM_SolverSubstep_Zone times should decrease and become more
proportional to bond count.

**Status:** PENDING
