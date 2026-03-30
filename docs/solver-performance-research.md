# MFD Solver Performance Research
## 2026-03-27 — Deep Analysis for Multi-Engineer Review

### Purpose
This document captures all research findings from a deep performance analysis of the MFD
physics solver. The goal: achieve performance comparable to or BETTER than Unity DOTS Physics
for bond-based fracture simulation. This is the foundation for iterative optimization work.

---

## 1. The Competition: Unity DOTS / Burst

### What Burst Actually Is
- LLVM-based AOT compiler for HPC# (a C99-like subset of C#: no GC, no virtual calls, no boxing)
- Current LLVM version: 14.0.6
- Runtime SIMD targets: SSE2 + AVX2 (AVX-512 NOT supported at runtime)
- Auto-promotes float3 to float4 in registers (8x+ over MSVC scalar codegen for gameplay math)

### Burst's Real Advantage: Aliasing Analysis
The Job System safety rules (`[ReadOnly]`, `[WriteOnly]`, `[NoAlias]`) give Burst guaranteed
`__restrict` semantics on all container fields. This enables auto-vectorization that MSVC cannot
achieve without explicit `__restrict`. Documented impact: **32x difference** between aliased and
non-aliased codegen for a copy loop.

We already have `__restrict` on our solver pointers. This puts us on equal footing.

### DOTS ECS Memory Layout
- **16KB chunks** (fits L1 cache)
- **Chunked-SoA**: within each chunk, pure SoA per component type
- Per-entity overhead: exactly 8 bytes (Entity ID)
- Swap-back removal keeps arrays contiguous

### Unity Physics Performance (Honest Assessment)
- **10K rigid bodies: 16-20 FPS on laptop** — not impressive
- Stateless PGS/Sequential Impulse solver with graph coloring (max 64 colors)
- **No warm starting, no contact caching** — deliberate for simplicity/networking
- Havok for DOTS is documented as 2x+ faster
- Their solver is architecturally equivalent to our 6-color XPBD GS

### Verdict
Burst produces codegen comparable to Clang -O1 for math-heavy code. It is NOT magic — it is
LLVM with good aliasing info. A C++ engine with proper `__restrict`, SoA layout, and explicit
SIMD intrinsics can match or exceed Burst output. Unity Physics specifically is beatable with
warm starting and SIMD.

---

## 2. Our Solver Architecture (Current State)

### What's Right
- SoA layout for solver state (`px[], py[], pz[]` separate arrays) and bonds
- 6-color Gauss-Seidel: **provably optimal** for 6-connected 3D grid bonds
- `__restrict` qualifiers on all inner loop pointers
- Branchless broken-bond handling
- Parallel dispatch via SolverWorkers (main thread participates)
- `memset` for lambda reset, pre-computed `inv_dt2`
- InteractionZone scoping (just implemented) reduces bond count 150x

### What's Wrong (P1 Critical Issues)

#### P1-03: Connectivity allocates 110K vectors per call
`find_regions()` at connectivity.cpp:12 creates `vector<vector<uint32_t>> adj(total_cells)`.
For a 48^3 grid, that is 110K inner vectors. MSVC `std::vector` has NO small-buffer optimization.
Every non-empty inner vector heap-allocates. Called per substep = **800K heap allocations/frame**.
At ~50-100ns per malloc on Windows = **80-160ms/frame from allocations alone**.

**Fix**: Flat CSR (Compressed Sparse Row) adjacency — two arrays, two allocations total.

#### P1-01/02: Predict/velocity loops scan all 110K cells
`solver_substep()` at solver.cpp:135 iterates ALL grid cells with `if (inv_mass[i] <= 0) continue`.
With zone scoping, ~1K cells are active out of 110K. That is 99% wasted cache traffic —
4.4MB of useless `inv_mass` reads per frame (10 substeps x 2 loops x 110K x 4 bytes).

**Fix**: Maintain `active_cells[]` index array. Predict/velocity loops iterate only active cells.

#### P1-07: Full grid reinit on topology change mid-substep
`init_solver_from_grid()` iterates ALL 110K cells whenever topology changes (promotion/demotion).
During active fracture, this can happen multiple times per substep.

**Fix**: Incremental update — only touch cells that changed.

#### P1-06: Connectivity ran every substep (FIXED)
Was calling `find_detached_regions()` unconditionally. Now gated by `any_broken || needs_connectivity_scan`.

---

## 3. Theoretical Performance Analysis

### Memory Hierarchy (Zen4)
| Level | Size | Latency | Floats |
|-------|------|---------|--------|
| L1D | 32KB | 4-5 cycles | 8,192 |
| L2 | 1MB | 12-14 cycles | 256K |
| L3 | 32MB/CCD | 30-50 cycles | 8M |
| DRAM DDR5 | - | ~400 cycles | - |

### Working Set Analysis
- 1K active cells (zone): 1K x 40B solver state = 40KB → fits L2, borders L1
- 3K bonds (zone): 3K x 36B = 108KB → fits L2
- Combined: ~150KB → **L2 resident** with zone scoping. Without zone: 40MB+ → L3 spill

### Per-Bond Compute Budget
Each bond solve: ~30-40 FLOPs (distance, normalize, constraint, correction)
Critical path: `sqrt(dist_sq)` → 14-16 cycles scalar, or 8-10 cycles with rsqrt+NR

### Theoretical Peak (Single Core, AVX2, Zen4 @ 5GHz)
- 2 FMA units x 8 floats x 2 ops x 5GHz = **160 GFLOPS**
- At 30-40 FLOPs/bond: ~4-5B bonds/sec theoretical
- Real-world (memory, dependencies): **500M-1.5B bonds/sec** with good optimization
- Current (estimate from 11ms for ~3K bonds x 10 substeps x 4 iterations): ~50M bonds/sec
- **Gap: 10-30x improvement available**

### Store Port Bottleneck
Zen4 has 1 store port/cycle. Each bond writes 7 values (6 position corrections + 1 lambda).
Minimum 7 cycles/bond from stores alone. With 2-bond unrolling, FMA units can fill the gaps.

---

## 4. Algorithmic Improvements

### Warmstarting (2-4x convergence improvement)
Store XPBD lambda multipliers between frames. Initialize each frame's solve with previous
values. For stable structures (most of the world most of the time), the previous frame's
solution is an excellent initial guess. Reduces effective iteration count by 2-4x.

**Implementation**: Persist `bonds.lambda[]` across frames instead of `memset(0)`. Reset only
when bonds are regenerated (topology change).

### Chebyshev Acceleration (2-3x fewer iterations)
Apply Chebyshev semi-iterative weights to GS iterations. Requires spectral radius estimate
(computable analytically for regular grid). Reduces iteration count from O(N) to O(sqrt(N)).

**Concern for fracture**: Spectral radius changes when bonds break. Solutions:
- Re-estimate periodically (few power iterations, negligible cost)
- Conservative estimate (slightly over, still converges)
- Reset sequence on major fracture events

### Macklin 2019: "Don't Iterate, Substep"
More substeps with fewer iterations per substep is strictly superior for XPBD:
- Better energy conservation
- Reduced numerical damping
- Better fracture timing resolution
- Often less total compute for same quality

**Recommendation**: Target 10-16 substeps x 1-2 GS iterations (current: 10 substeps x 4 iterations).
With warmstarting, 1-2 iterations may suffice.

### Regular Grid Offset Exploitation
For each color, bond endpoints have a FIXED offset on a regular grid:
- +X bonds: cell_b = cell_a + 1
- +Y bonds: cell_b = cell_a + dim
- +Z bonds: cell_b = cell_a + dim*dim

No gather/scatter needed! Use contiguous loads from offset base addresses.
This eliminates the main obstacle to SIMD vectorization.

### Island Detection for Independent Solving
Fracture creates independent connected components. Each can be solved on a separate thread
with zero synchronization. Small fragments (<64 cells) can use direct solve (Cholesky).
Use union-find structure, O(alpha(N)) amortized per operation.

---

## 5. Micro-Architecture Optimizations

### rsqrt + Newton-Raphson (3-4x on critical path)
Replace `std::sqrt(dist_sq)` + `1.0f / dist` with:
```cpp
__m256 y = _mm256_rsqrt_ps(dist_sq);
__m256 half_x = _mm256_mul_ps(dist_sq, _mm256_set1_ps(0.5f));
y = _mm256_mul_ps(y, _mm256_fnmadd_ps(half_x, _mm256_mul_ps(y, y), _mm256_set1_ps(1.5f)));
// y = 1/sqrt(dist_sq) with ~22-bit accuracy
```
Cost: ~8-10 cycles vs ~24-30 cycles for sqrt+div. 22-bit accuracy is more than sufficient
for an iterative solver that corrects residual error.

### AVX2 Bond Solver
MSVC will NOT auto-vectorize the bond solve loop due to indirect indexing. Must write explicit
intrinsics. Process 8 bonds per iteration using `_mm256_i32gather_ps` for position loads,
scalar extract+write for corrections (AVX2 lacks scatter).

Better: exploit regular grid offsets (no gather needed for structured bonds).

### Spin-Wait Barrier for SolverWorkers
Current: mutex + condvar = 3-10us per dispatch. With 24 dispatches/substep x 10 substeps =
240 dispatches/frame → ~120-240us pure overhead.

Spin-wait: ~200-500ns per dispatch → ~5-12us total. Critical for small grids where dispatch
overhead is 22% of substep time.

### Compiler Flags
```cmake
target_compile_options(mfd PRIVATE
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<CONFIG:Release>>:
        /arch:AVX2 /fp:fast /FAs /Qvec-report:2>
)
```
- `/arch:AVX2`: VEX encoding everywhere, enables 256-bit ops
- `/fp:fast`: enables FMA fusion, rsqrt, reordering
- `/FAs`: assembly listings for inspection
- `/Qvec-report:2`: auto-vectorization report

### Assembly Inspection Workflow
1. Build with `/FAs` → find .asm files next to .obj
2. Check SIMD: `grep -E "vaddps|vmulps|vfmadd" solver.cpp.asm` (good)
3. Check scalar: `grep -E "addss|mulss|sqrtss" solver.cpp.asm` (bad)
4. Use AMD uProf for IBS (instruction-based sampling) hardware counters
5. Use Godbolt (godbolt.org) for rapid iteration on isolated functions

---

## 6. Prioritized Action Plan

### Phase 1: Eliminate Waste (Expected: 10-50x improvement)
1. Flat CSR adjacency in `find_regions()` — zero heap allocs
2. Active cell index for predict/velocity loops — 99% less work
3. Incremental solver state update on topology change
4. Connectivity scan gating (DONE)

### Phase 2: Better Algorithms (Expected: 2-4x on top of Phase 1)
5. Warmstarting (persist lambda between frames)
6. Reduce iterations from 4 to 1-2 (enabled by warmstarting)
7. Add `/arch:AVX2 /fp:fast` compiler flags

### Phase 3: SIMD (Expected: 2-4x on top of Phase 2)
8. rsqrt + Newton-Raphson replacing sqrt+div
9. AVX2 intrinsic bond solver (8-wide)
10. Regular grid offset exploitation (eliminate gather/scatter)

### Phase 4: Threading (Expected: Nx improvement)
11. Spin-wait barrier for SolverWorkers
12. Island detection for independent fragment solving

### Phase 5: Algorithmic (Future scaling)
13. Chebyshev acceleration
14. Spatial tiling with temporal blocking (for >64^3 grids)
15. Rigid island sleeping
16. Multigrid preconditioner (for >128^3 active zones)

---

## 7. Key References

- Macklin & Muller 2016: "XPBD: Position-Based Simulation of Compliant Constrained Dynamics"
- Macklin 2019: "Small Steps in Physics Simulation" — substep vs iteration analysis
- Fratarcangeli et al 2016: "Vivace" — colored GS analysis, Chebyshev for PBD
- Agner Fog: Instruction Tables + Microarchitecture manuals (agner.org/optimize)
- AMD Family 19h Optimization Guide (Zen4 pipeline details)
- Casey Muratori: Performance-Aware Programming series (Five Multipliers)
- Fabian Giesen: Cache coherency primer, dataflow graphs
- Unity Burst docs: Loop vectorization, memory aliasing, HPC# restrictions
- Unity Physics: Simulation pipeline, graph coloring with 64 phases
- Catto 2024: "Solver2D" GDC talk — modern constraint solver design
- Sebastian Schoener 2025: Burst codegen analysis vs MSVC

---

## 8. Current Metrics (Baseline for Comparison)

| Scenario | Bonds | Substeps x Iters | ms/frame | FPS |
|----------|-------|-------------------|----------|-----|
| sledge_strike (zone r=8) | ~3K | 10 x 4 | 11.2 | ~89 |
| progressive (expanding zone) | ~3-6K | 10 x 4 | 14.6 | ~68 |
| pick_vs_sledge (full 12^3) | ~4.7K | 10 x 4 | 12.4 | ~81 |

All 82 MFD unit tests pass (392 assertions).
All 3 eval scenarios pass gates.

These are the BEFORE numbers. Every optimization should be measured against these.
