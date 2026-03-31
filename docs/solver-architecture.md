# MFD Solver Architecture
## Target: Packed Lattice Multigrid Solver

### Document Status
Consolidated from multi-engineer review, 2026-03-27. All claims are either measured
from this repo or cited to a specific primary source. Unsourced speedup estimates removed.

---

## 1. Current Solver (What Exists)

### Measured Baseline
Source: `test_results/bench_baselines/baseline_2026-03-27.json`
CPU: 24 logical cores, 4392 MHz, 48KB L1D, 1MB L2, 32MB L3 (Intel P-core class)
Compiler: MSVC 19.44, /O2, Release

**Note:** BM_BondSolveRange calls `solver_substep()` (predict + lambda reset + solve +
force recovery + velocity update), NOT an isolated bond kernel. All times below are
full-substep measurements. There is no isolated bond-kernel benchmark yet.

| Benchmark | Grid/Zone | Bonds | cpu_time (us) |
|-----------|-----------|-------|:-------------:|
| BM_BondSolveRange/8 | 8^3 full | 224 | 1.48 |
| BM_BondSolveRange/12 | 12^3 full | 1,696 | 9.63 |
| BM_BondSolveRange/16 | 16^3 full | 5,568 | 29.30 |
| BM_BondSolveRange/24 | 24^3 full | 25,120 | 136.72 |
| BM_BondSolveRange/32 | 32^3 full | 68,096 | 376.99 |
| BM_SolverSubstep/32 | 32^3 full | 68,096 | 1,220.70 |
| BM_SolverSubstep_Zone/4 | 48^3, r=4 | 1,305 | 836.68 |
| BM_SolverSubstep_Zone/8 | 48^3, r=8 | 8,109 | 983.10 |
| BM_SolverSubstep_Zone/16 | 48^3, r=16 | 51,136 | 962.18 |
| BM_FindRegions/24 | 24^3 full | 25,120 | 1,317.77 |
| BM_SimStep/16 | 16^3 full | 5,568 | 8,125 |

**Key observation:** Zone substep time is near-flat from 1.3K to 51K bonds (837us to
983us). This strongly suggests non-bond overhead dominates, but the exact breakdown
requires an isolated bond kernel benchmark (not yet built) or hardware counter profiling.

### Architecture
- SoA layout for solver state and bonds (correct)
- 6-color Gauss-Seidel: provably optimal coloring for 6-connected 3D grid
- `__restrict` on inner loop pointers
- Parallel dispatch via SolverWorkers (main thread participates)
- InteractionZone scoping reduces bond count (implemented this session)
- Connectivity scan gated by `any_broken || needs_connectivity_scan` (fixed this session)

### Known Problems (Verified in Code)
- `solver.cpp:135, :179` --predict/velocity loops iterate ALL grid cells (110K for 48^3)
  regardless of how many are active. Cells with `inv_mass <= 0` are skipped via branch.
- `solver.cpp:146` --lambda memset every substep (prevents warmstarting)
- `bonds.cpp:138` --bonds sorted by color only, not by endpoint order within color
- `connectivity.cpp:12` --`vector<vector<uint32_t>> adj(total_cells)` creates 110K vector
  objects per call. Inner heap allocations occur only for cells with neighbors (~50-60K
  for a full 48^3 grid). Cost is significant but has not been measured with allocation counters.
- `simulation.h:19` --`use_simd` config flag is accepted but never acted on. No SIMD
  intrinsics exist anywhere in the solver.
- Solver operates on global grid indices. Position arrays are 110K elements (1.3MB total
  for px/py/pz). Active cells in a zone are ~1K, scattered within these large arrays.

---

## 2. Target Architecture

### Packed Active Brick Domain + Lattice-Native Operator + Matrix-Free Multigrid

Three components working together:

### 2a. Packed Active Brick Domain
The active region is decomposed into dense, fixed-size bricks (e.g. 8x8x8 = 512 cells).
Each brick maintains structured local indexing: cell (lx, ly, lz) within the brick maps
to local index `lx + ly*8 + lz*64`. Only bricks containing active cells are allocated
and solved. Inactive cells within a brick are marked via an occupancy mask.

This is NOT an arbitrary active-cell compaction with a random `global_to_local` remap.
Structured brick-local indexing is what makes implicit neighbor math valid (see 2b).

- Position arrays per brick: 512 cells x 12 bytes (px/py/pz) = 6KB (fits L1)
- Predict/velocity loops iterate only allocated bricks, skip cells via occupancy mask
- Working set is proportional to active brick count, not global grid size

Prior art: OpenVDB 8^3 leaf nodes (Museth, 2013), SPGrid (Setaluri et al., SIGGRAPH Asia
2014), Noita 64x64 dirty-rect chunks.

### 2b. Lattice-Native Bond Storage
On a regular grid, bond topology is implicit. Currently stored as generic edge lists:
```
cell_a[b], cell_b[b]    --8 bytes (indices)
rest_distance[b]         --4 bytes (always == cell_size)
```
All redundant. Lattice-native stores three per-cell bond fields:
```
x_bond[cell]: lambda, compliance, broken   --+x neighbor bond
y_bond[cell]: lambda, compliance, broken   --+y neighbor bond
z_bond[cell]: lambda, compliance, broken   --+z neighbor bond
```

**Critical requirement:** Implicit neighbor indexing (x_bond[i] connects cell i to cell
i+1) is only valid when the packed array preserves structured spatial layout. An arbitrary
`active_cells[]` list with random global_to_local remap does NOT give you i+1 neighbors.
This is why packed active BRICKS with structured local indexing are required --within
an 8^3 brick, the +x neighbor of local cell i IS local cell i+1 (for interior cells).
Boundary cells whose neighbor is in an adjacent brick require explicit handling.

rest_distance is constant (cell_size). Broken can be a bitfield or occupancy mask.

Benefits: eliminates ~12 bytes/bond, converts interior bond access to sequential streaming,
enables straightforward SIMD for interior bonds.

Prior art: Structured-grid PDE solvers, SPGrid stencil offsets.

### 2c. Matrix-Free Multigrid
MGPBD (Li et al., SIGGRAPH 2025, arXiv:2505.13390) demonstrates that algebraic multigrid
as a preconditioner for XPBD achieves convergence that standard XPBD iteration cannot
match regardless of iteration count. On a regular voxel grid:

- Geometric coarsening is trivial (2x in each dimension)
- Restriction/prolongation operators are simple averaging/injection
- The smoother IS our existing colored GS
- "Lazy setup" reuses hierarchy when topology is static, rebuilds only at fracture sites

This is not a polish item. For frontier solver performance on regular grids, multigrid
is one of the main architectural endgames alongside packed domains.

Source: github.com/chunleili/mgpbd, arXiv:2505.13390

### 2d. Adaptive Rigid-Deforming Decomposition (Frontier Track)
Most of a fractured body is rigid or near-rigid at any given moment. Only crack tips
and recent damage zones need per-cell DOF resolution. The hybrid solver:

1. Classifies cells into a deforming band (near cracks) and rigid clusters (elsewhere)
2. Reduces rigid clusters to 6 DOF (translation + rotation) instead of 3N positional DOFs
3. Solves the mixed system: full XPBD on the band, rigid-body update on clusters
4. Interface bonds couple band cells to rigid cluster surfaces via linearized kinematics

State space: y = [x_B, q_1, ..., q_m] where x_B are band cell positions and q_k are
6-DOF rigid coordinates. For cell i in cluster k: x_i(q_k) = t_k + R_k * r_i.

Classification: cell is in deforming band if within k bond-hops of broken/damaged bonds,
or near active contact. Everything else is rigid-eligible. Spectral criterion: collapse
to rigid when non-rigid deformation energy is below threshold.

This is the formulation-level win after multigrid: multigrid kills long-range error,
the hybrid solver removes unnecessary DOFs entirely. Combined, they represent the
strongest known architecture for sparse fracture on regular grids.

See: experiments/solver_program.md Section 9 for full mathematical formulation.

---

## 3. Implementation Phases

### Phase 1: Packed Active Brick Domain
1. Define 8^3 brick structure with structured local indexing + occupancy mask
2. Allocate bricks that overlap the active zone
3. Predict/velocity loops iterate only allocated bricks, skip via occupancy
4. Position/velocity data lives in per-brick compact arrays

### Phase 2: Lattice-Native Bonds + Data Layout
5. Three per-cell bond fields replacing edge lists
6. Implicit endpoints (cell_b = cell + stride)
7. Hot/cold split: lambda+compliance+broken (every iteration) vs yield+force (per substep)
8. Broken as bitfield

### Phase 3: Solver Improvements
9. Warmstarting --persist lambda between frames (stop memsetting)
10. TGS-style --more substeps, fewer iterations (per Macklin 2019, Catto 2024 Solver2D)
11. Flat CSR adjacency in connectivity (eliminate heap allocations)
12. `/arch:AVX2 /fp:fast` compiler flags

### Phase 4: SIMD
13. AVX2 bond solve (lattice-native layout makes this sequential, no gathers)
14. rsqrt + Newton-Raphson for distance normalization
15. True isolated kernel benchmark to measure SIMD impact

### Phase 5: Multigrid (Parallel Track)
16. Geometric multigrid hierarchy on regular grid (coarsen 2x per level)
17. V-cycle: restrict residual -> coarse solve -> prolongate correction -> smooth
18. Lazy setup: rebuild hierarchy only at fracture sites
19. Integration with packed brick domains

### Phase 6: Scaling
20. Island decomposition for independent fragments on separate threads
21. Chebyshev acceleration (Wang 2015, not Fratarcangeli 2016)
22. Multi-brick scheduling for large active domains (multiple 8^3 bricks)

---

## 4. GPU Assessment

GPU compute is unlikely to help at our current interaction zone scale (1K-10K bonds).
Dispatch overhead for Vulkan/D3D12 compute is approximately 5-15us per dispatch
(platform and driver dependent). With multiple dispatches per substep across multiple
substeps, overhead accumulates relative to the small compute workload.

PhysX documentation states GPU can provide "extremely large performance advantages"
for scenes with "several thousand active rigid bodies." This is a qualitative statement
about rigid bodies, not a precise crossover threshold for bond constraints. The exact
break-even depends on dispatch overhead, data transfer costs, and whether state can
remain GPU-resident across frames. Sources: PhysX 5.4 GPU Rigid Bodies docs.

For our current workload (1K-10K bonds per zone), the CPU path is the primary
optimization target. GPU should be evaluated empirically if zone sizes grow
significantly, not assumed to be slower based on theoretical overhead estimates alone.

Established GPU solver approaches include Jacobi with under-relaxation (FleX:
Macklin 2014) and the recent JGS2 (Lan et al., SIGGRAPH 2025, arXiv:2506.06494),
which offers improved Jacobi convergence. Both are research-validated but would
need engineering effort to integrate with our fracture detection pipeline.

---

## 5. Academic References (Verified, Primary Sources Only)

**Directly applicable:**
- Li et al. 2025, "MGPBD: Multigrid Accelerated Global XPBD Solver," SIGGRAPH.
  arXiv:2505.13390. github.com/chunleili/mgpbd
- McGraw 2024, "Gram-Schmidt Voxel Constraints for Real-Time Destructible Soft Bodies,"
  MIG (Best Paper + Best Presentation). Note: explicitly a stylized/fast method that
  trades physical accuracy for speed. Useful for voxel constraint design, not a direct
  validation of physically-grounded bond fracture.
- Macklin 2019, "Small Steps in Physics Simulation." Substep vs iteration tradeoff.
- Catto 2024, "Solver2D." box2d.org/posts/2024/02/solver2d/. TGS Soft design rationale.
- Wang 2015, "A Chebyshev Semi-Iterative Approach for Accelerating Projective and
  Position-based Dynamics." The actual Chebyshev acceleration paper (NOT Fratarcangeli).
- Fratarcangeli et al. 2016, "Vivace." Parallel randomized Gauss-Seidel analysis.
  Separate from Chebyshev --do not conflate.
- Setaluri et al. 2014, "SPGrid." SIGGRAPH Asia. Sparse grid with virtual memory,
  Morton encoding, precomputed stencil offsets.

**GPU / advanced solvers:**
- Chen & Yuksel 2024, "Vertex Block Descent," SIGGRAPH. Developed at Roblox Research.
  Roblox's own SIGGRAPH 2024 article describes the work as "speculative and forward-looking."
- Giles & Yuksel 2025, "Augmented Vertex Block Descent," SIGGRAPH.
- Lan et al. 2025, "JGS2," SIGGRAPH. arXiv:2506.06494. Near-Newton Jacobi. Research code.
- Lu et al. 2025, "Domain-Decomposed Projective Dynamics," SIGGRAPH (Best Paper HM).
- Yang et al. 2025, "Fast Bond-Based Peridynamic Program Based on GPU," Engineering
  Analysis with Boundary Elements. Bond-based peridynamics on CUDA.
- Macklin et al. 2014, "Unified Particle Physics for Real-Time Applications" (FleX).

**Engines (primary docs only):**
- PhysX 5.4 docs: nvidia-omniverse.github.io/PhysX/physx/5.4.1/docs/
- Jolt Physics docs: jrouwe.github.io/JoltPhysics/
- Catto 2024, "Solver2D": box2d.org/posts/2024/02/solver2d/

**Compiler / micro-architecture:**
- Agner Fog instruction tables and microarchitecture manual (agner.org/optimize)
- Unity Burst 1.8 aliasing docs (32x verified claim)
- Unity Physics 1.4 / 6.5 design philosophy (stateless design, verified)

---

## 6. What This Document Does NOT Claim

- No specific speedup multipliers for unimplemented optimizations
- No memory bandwidth numbers derived from theoretical models (need measured counters)
- No attribution of time to sub-components without isolated benchmarks
- No GPU crossover threshold presented as a hard number
- No claims about VBD shipping in production game engines
- No comparison of Burst to a specific Clang optimization level
