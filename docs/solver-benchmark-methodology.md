# Solver Benchmark Methodology
## Iterative Optimization with Automated Measurement

---

## 1. The Loop (Karpathy Ratchet)

```
1. READ: current benchmark JSON, assembly listings, git log
2. HYPOTHESIZE: one specific change with an expected direction (not magnitude)
3. IMPLEMENT: single focused change, commit to git
4. BENCHMARK: run full suite -> results JSON (fixed scenarios, fixed config)
5. VERIFY: all 82 unit tests PASS, all 3 eval gates PASS
6. DECIDE:
   - Improved + tests pass -> KEEP commit, update baseline
   - Same or worse -> git revert, log what we learned
7. GOTO 1
```

Every change is measured. No "I think it's faster."
Git is the audit trail. Every experiment is a commit.

---

## 2. Benchmark Suite

### What Exists (tests/solver_bench.cpp)

**IMPORTANT:** BM_BondSolveRange is misnamed. It calls `solver_substep()`, which includes
predict, lambda reset, solve, force recovery, and velocity update. It is NOT an isolated
bond kernel benchmark. There is also a double memset (benchmark zeros lambda, then
solver_substep zeros it again). These issues must be fixed before deriving kernel-level
conclusions.

| Benchmark | What it actually measures | Scale args |
|-----------|-------------------------|------------|
| BM_BondSolveRange | Full solver_substep (1 iter, serial) | 8, 12, 16, 24, 32 |
| BM_SolverSubstep | Full solver_substep (4 iter, parallel) | 8, 12, 16, 24, 32 |
| BM_SolverSubstep_Zone | Full substep on 48^3 with zone | r=4, 6, 8, 12, 16 |
| BM_GenerateBonds | Bond generation from grid | 8, 16, 32 |
| BM_GenerateBonds_Zone | Bond generation with zone | r=4, 8, 16 |
| BM_FindRegions | Connectivity BFS | 8, 12, 16, 24 |
| BM_FindRegions_Zone | Connectivity with zone | r=4, 8, 16 |
| BM_InitSolver | Solver state init | 16, 32, 48 |
| BM_SimStep | Full sim.step() | 8, 12, 16 |
| BM_SimStep_Zone | Full step with zone | r=4, 8, 12 |

### What's Missing (Must Build)

1. **Isolated bond solve kernel** --time ONLY `solve_bonds_range()`, exclude predict/velocity/force recovery. Required before any kernel-level performance attribution.
2. **Isolated predict loop** --time only the predict section of solver_substep.
3. **Isolated velocity update** --time only the velocity update section.
4. **Per-color timing** --breakdown by color within the solve pass.
5. **Allocation-counting benchmark** --measure heap allocations in find_regions.

### Running

```powershell
# Full suite with JSON output
build\gpu\tests\Release\solver_bench.exe --benchmark_format=json --benchmark_out=test_results\bench_baselines\baseline.json

# Specific benchmark
build\gpu\tests\Release\solver_bench.exe --benchmark_filter="BM_SolverSubstep_Zone"

# Unit tests (must pass)
build\gpu\tests\Release\mfd_tests.exe

# Eval gates (must pass)
build\gpu\Release\mfd_eval.exe --headless
```

### Statistical Rigor
All benchmarks should use `->Repetitions(5)->ReportAggregatesOnly(true)`.
Currently they use single repetitions --this should be fixed.

### Metric Source
- **Single-thread micro-benchmarks:** use `cpu_time` (deterministic, excludes scheduling)
- **Threaded / end-to-end benchmarks:** use `real_time` (includes dispatch overhead)
- Current docs have mixed these. Standardize on cpu_time for BM_BondSolveRange and
  BM_SolverSubstep, real_time for BM_SimStep.

---

## 3. Assembly Inspection

CMake already enables `/FAs /Qvec-report:2` for the mfd library and solver_bench
(added in tests/CMakeLists.txt this session). After a Release build:

```powershell
# Find assembly listings
Get-ChildItem -Recurse build\gpu -Filter "*.asm" | Where-Object { $_.FullName -match "mfd" }

# Check vectorization (good: packed instructions)
Select-String -Pattern "vaddps|vmulps|vfmadd|vsqrtps|vrsqrtps" path\to\solver.asm | Measure-Object

# Check scalar (bad: scalar instructions in hot loop)
Select-String -Pattern "addss|mulss|sqrtss|divss" path\to\solver.asm | Measure-Object

# MSVC vectorization report appears in build output as:
#   info C5001: loop vectorized
#   info C5002: loop not vectorized due to reason 'NNN'
```

The /FAs flag is set in tests/CMakeLists.txt for the mfd and solver_bench targets.
After a Release build, .asm files appear alongside .obj files in the build tree.
Check for their presence with:
```powershell
Get-ChildItem -Recurse build\gpu -Filter "*.asm" | Where-Object { $_.FullName -match "mfd" }
```

---

## 4. Comparison Scripts

`tools/bench_compare.py` compares the **lab-notebook JSON schema** (BenchmarkRun format
from bench_tracker.h), NOT Google Benchmark JSON. Running it against solver_bench output
will not work. A Google Benchmark-compatible comparison tool is needed.

Google Benchmark includes `tools/compare.py` in its distribution. Alternatively, use
`benchmark_tools/compare.py` from the google/benchmark repo.

---

## 5. Profiling Tools

- **AMD uProf** (free) --IBS instruction-level counters if CPU is AMD Zen
- **Intel VTune** (free for personal) --PEBS counters if CPU is Intel
- **RDTSC profiler** --available via engine's `profiler.h` (PROFILE_FUNCTION, PROFILE_SCOPE).
  Currently not instrumented in any solver function.
- **Tracy** --not integrated, but available

The 48KB L1D in the baseline JSON indicates Intel P-core class. Use VTune or
Superluminal for hardware counter profiling.

---

## 6. Existing Infrastructure

| Tool | Location | Status |
|------|----------|--------|
| Google Benchmark | engine/ FetchContent | Available, linked by solver_bench |
| Highway (hwy) v1.2.0 | engine/ FetchContent | Built; used in engine/benchmarks/validation/stream_validation.cpp |
| doctest | engine/ FetchContent | Used for all unit tests |
| RDTSC profiler | engine/src/profiler.h | Available, not instrumented in solver |
| BenchTracker | src/mfd/bench_tracker.h | JSON lab notebook, 29 results in test_results/lab_notebook/ |
| test_performance.cpp | tests/test_performance.cpp | 5 doctest perf benchmarks |
| bench_compare.py | tools/bench_compare.py | Compares lab-notebook JSON (not gbench) |
| TestReport | engine/src/test_report.h | Frame timing + stats framework |

---

## 7. Optimization Log Format

Each optimization iteration appends to `docs/solver-optimization-log.md`:

```markdown
## Optimization #N: [Short Description]
**Date**: YYYY-MM-DD  |  **Git Hash**: abc1234  |  **Status**: KEPT / REVERTED

### Hypothesis
[What we expected to change and why --direction only, no magnitude claims]

### Change
[Files modified, what was done]

### Measured Results
[Direct from benchmark JSON --no derived/subtracted numbers]

| Benchmark | Before (us) | After (us) | Delta |
|-----------|-------------|------------|-------|

### Tests
- Unit tests: NN/82 PASS
- Eval gates: N/3 PASS

### Analysis
[What we learned --factual observations only]
```
