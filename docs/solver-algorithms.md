# Solver Algorithms -- Detailed Specifications for Engineer Review

Each section describes one technique from the experiment ladder.
Review for correctness BEFORE implementation.

---

## Algorithm 1: Active Cell Index

### Problem
`solver_substep()` in `src/mfd/solver.cpp` iterates ALL grid cells (110K for 48^3)
in predict and velocity update loops. Most cells have `inv_mass == 0` (static) and
are skipped via branch. The iteration count is proportional to grid size, not active
cell count.

### Approach
Maintain a list of cell indices where `inv_mass > 0`. Predict and velocity loops
iterate this list instead of scanning all cells.

### Data Structure
```cpp
// Added to SolverState in solver.h:
std::vector<uint32_t> active_cells;  // indices into px/py/pz where inv_mass > 0
uint32_t active_count = 0;
```

### Build (in init_solver_from_grid, after setting inv_mass):
```
active_cells.clear()
for i = 0 to total_cells - 1:
    if inv_mass[i] > 0:
        active_cells.push_back(i)
active_count = active_cells.size()
```

### Predict loop (replaces solver.cpp:135-144):
```
for a = 0 to active_count - 1:
    i = active_cells[a]
    prev_p[i] = p[i]
    vy[i] += -g * dt
    p[i] += v[i] * dt
```

### Velocity update loop (replaces solver.cpp:179-184):
```
for a = 0 to active_count - 1:
    i = active_cells[a]
    v[i] = (p[i] - prev_p[i]) / dt
```

### Fallback
Tests that manually create SolverState (via `state.init(N)` without calling
`init_solver_from_grid`) will have `active_count == 0`. The solver must detect
this and fall back to the old full-scan loop. Check: `if (active_count > 0)
use index; else scan all with branch`.

### Correctness Invariant
For every cell i: `inv_mass[i] > 0` implies `i` is in `active_cells`.
The set of cells processed by predict/velocity must be identical before and after.

### Known Limitation
Active cells are scattered in the 110K-element position arrays. The indirect access
pattern `px[active_cells[a]]` is a gather into large arrays. This may not improve
cache behavior compared to sequential scan with branch skip. The real cache win
requires packed position arrays (Algorithm 2). This algorithm is primarily a
correctness stepping stone.

### Files Modified
- `src/mfd/solver.h` -- add active_cells, active_count to SolverState
- `src/mfd/solver.cpp` -- build list in init_solver_from_grid, use in predict/velocity

### Current Status
IMPLEMENTED but test failure discovered: tests that manually create SolverState
don't build the active list. Fallback path added but not yet verified.

---

## Algorithm 2: Packed Brick Domain

### Problem
Even with active cell indexing, position arrays are 110K elements. Accessing
`px[active_cells[a]]` where indices are scattered across a large array produces
poor cache behavior. The working set for positions is 1.3MB (far exceeds L1).

### Approach
Organize the active region into dense 8x8x8 bricks with structured local indexing.
Each brick has contiguous position arrays of 512 cells. Only bricks overlapping
the active zone are allocated.

### Data Structure
```cpp
struct SolverBrick {
    float px[512], py[512], pz[512];
    float prev_px[512], prev_py[512], prev_pz[512];
    float vx[512], vy[512], vz[512];
    float inv_mass[512];
    uint64_t occupancy[8];  // 512-bit mask: 1 = active cell, 0 = empty/static

    int origin_x, origin_y, origin_z;  // global grid coords of local (0,0,0)
};

// Local index within brick:
//   local_idx = lx + ly * 8 + lz * 64
//   where lx, ly, lz in [0, 7]
//
// Global grid coords from local:
//   gx = origin_x + lx
//   gy = origin_y + ly
//   gz = origin_z + lz
```

### Brick Allocation
```
Given InteractionZone with min/max bounds:
    brick_min_x = floor(zone.min_x / 8)
    brick_max_x = floor(zone.max_x / 8)
    ... same for y, z ...

    for each (bx, by, bz) in brick range:
        allocate SolverBrick
        brick.origin = (bx*8, by*8, bz*8)
        for each cell (lx, ly, lz) in [0,7]^3:
            gx = brick.origin_x + lx
            gy = brick.origin_y + ly
            gz = brick.origin_z + lz
            if grid.in_bounds(gx, gy, gz) and cell is in zone and is_solid:
                copy position/velocity from global grid
                set inv_mass from material
                set occupancy bit
            else:
                inv_mass = 0
                clear occupancy bit
```

### Predict/Velocity on Bricks
```
for each allocated brick:
    for local_idx = 0 to 511:
        if not occupancy_bit(local_idx): continue
        // same predict/velocity math, but on brick-local arrays
```

The key difference: `brick.px[local_idx]` is a sequential access into a 2KB array
(512 floats), not a scattered access into a 440KB array.

### Write-Back to Global Grid
```
for each allocated brick:
    for local_idx = 0 to 511:
        if not occupancy_bit(local_idx): continue
        gx = brick.origin_x + (local_idx % 8)
        gy = brick.origin_y + ((local_idx / 8) % 8)
        gz = brick.origin_z + (local_idx / 64)
        global_idx = grid.index(gx, gy, gz)
        global_px[global_idx] = brick.px[local_idx]
        // ... same for py, pz, vx, vy, vz
```

### Correctness Invariant
For every active cell: global grid state before step == brick state before step,
and global grid state after step == brick state after step (via write-back).

### Files to Create
- `src/mfd/solver_brick.h` -- SolverBrick struct, allocation, write-back
- `src/mfd/solver_brick.cpp` -- implementation

### Files to Modify
- `src/mfd/simulation.cpp` -- use brick solver when zone is active

---

## Algorithm 3: Lattice-Native Interior Bonds

### Problem
Current bond storage uses explicit edge lists: `cell_a[b]`, `cell_b[b]` per bond.
On a regular grid, these indices are redundant -- the +x neighbor of cell i is
always cell i+1 (within a brick row).

### Approach
Replace edge lists with three per-cell bond fields (one per axis). Interior bonds
(both endpoints in same brick) use implicit indices. Boundary bonds (cross-brick)
remain explicit.

### Data Structure
```cpp
// Per-brick, per-axis bond data:
struct AxisBonds {
    float lambda[512];      // hot: every iteration
    float compliance[512];  // hot: every iteration
    uint8_t broken[512];    // hot: every iteration (could be bitfield)
    float yield_force[512]; // cold: once per substep
    float force[512];       // cold: once per substep
};

// Per brick:
AxisBonds x_bonds;  // bonds in +x direction
AxisBonds y_bonds;  // bonds in +y direction
AxisBonds z_bonds;  // bonds in +z direction
```

### Interior Bond Solve (for +x axis within one brick)
```
stride_x = 1  // +x neighbor is local_idx + 1

for local_idx = 0 to 511:
    lx = local_idx % 8
    if lx == 7: continue  // boundary: +x neighbor is in adjacent brick
    if not occupancy(local_idx): continue
    if x_bonds.broken[local_idx]: continue

    neighbor_idx = local_idx + stride_x
    if not occupancy(neighbor_idx): continue

    // Standard XPBD constraint projection.
    // Convention matches existing solver (solver.cpp:105-137): d = x_a - x_b.
    ia = local_idx
    ib = neighbor_idx
    dx = brick.px[ia] - brick.px[ib]
    dy = brick.py[ia] - brick.py[ib]
    dz = brick.pz[ia] - brick.pz[ib]

    dist = sqrt(dx*dx + dy*dy + dz*dz)
    if dist < 1e-7: continue

    inv_dist = 1.0 / dist
    nx = dx * inv_dist              // n points from b toward a
    ny = dy * inv_dist
    nz = dz * inv_dist

    C = dist - rest_distance        // rest_distance is constant = cell_size
    alpha_tilde = x_bonds.compliance[local_idx] * inv_dt2
    w_a = brick.inv_mass[ia]
    w_b = brick.inv_mass[ib]
    denom = w_a + w_b + alpha_tilde

    delta_lambda = -(C + alpha_tilde * x_bonds.lambda[local_idx]) / denom
    x_bonds.lambda[local_idx] += delta_lambda

    // XPBD correction: dx_i = w_i * grad_i(C) * delta_lambda
    // With d = x_a - x_b, n = d/|d| (points from b toward a):
    //   grad_{x_a}(C) = +n,  grad_{x_b}(C) = -n
    // When C > 0 (stretched), delta_lambda < 0:
    //   dx_a = w_a * (+n) * delta_lambda < 0  -> a moves toward b. Correct.
    //   dx_b = w_b * (-n) * delta_lambda > 0  -> b moves toward a. Correct.
    // This matches solver.cpp:131-137 exactly.
    corr_a = w_a * delta_lambda
    corr_b = w_b * delta_lambda
    brick.px[ia] += nx * corr_a
    brick.py[ia] += ny * corr_a
    brick.pz[ia] += nz * corr_a
    brick.px[ib] -= nx * corr_b
    brick.py[ib] -= ny * corr_b
    brick.pz[ib] -= nz * corr_b
```

### Key Properties
- `ia` and `ib` are always `local_idx` and `local_idx + stride` -- no index array needed
- `rest_distance` is constant -- no per-bond storage needed
- `brick.px[ia]` and `brick.px[ib]` are 1 float apart in memory (stride 1 for +x)
- For +y: stride = 8, for +z: stride = 64
- All accesses are sequential through the brick arrays

### Color Partitioning
Within a brick, the 6-color scheme maps to:
- Color 0: +x bonds at even lx (lx = 0, 2, 4, 6)
- Color 1: +x bonds at odd lx (lx = 1, 3, 5) -- note lx=7 is boundary
- Color 2: +y bonds at even ly
- Color 3: +y bonds at odd ly
- Color 4: +z bonds at even lz
- Color 5: +z bonds at odd lz

No two bonds in the same color share a cell endpoint within the brick.

### Boundary Bonds
Bonds where one endpoint is in this brick and the other is in an adjacent brick:
- +x boundary: lx == 7, neighbor is in brick at (bx+1, by, bz), local_idx 0 + same ly*8 + lz*64
- +y boundary: ly == 7, neighbor is in brick at (bx, by+1, bz)
- +z boundary: lz == 7, neighbor is in brick at (bx, by, bz+1)

These require explicit cross-brick references:
```cpp
struct BoundaryBond {
    uint32_t brick_a;       // index of source brick
    uint16_t local_a;       // local index in brick_a
    uint32_t brick_b;       // index of neighbor brick
    uint16_t local_b;       // local index in brick_b
    float lambda;
    float compliance;
    uint8_t broken;
    float yield_force;
    float force;
};
```

Boundary bonds are ~25% of total (face cells of an 8^3 brick). They require
ownership rules to avoid write conflicts -- see Section 5 below.

### Correctness Invariant
Interior + boundary solve must converge to the same solution as the current
edge-list solver for the same bond configuration. Per-iteration lambda values
may differ (different processing order, different partitioning), but the
converged residual and final positions must match within float tolerance.
Verify by comparing constraint_rms and fragment_count_delta_pct, not
per-bond lambda equality.

---

## Algorithm 4: Hot/Cold Bond Split

### Problem
Every GS iteration touches lambda (4B) + compliance (4B) + broken (1B) per bond.
But the current layout also loads yield_force and force from the same cache lines.

### Approach
Split AxisBonds into hot and cold arrays:

```cpp
struct AxisBondsHot {
    float lambda[512];
    float compliance[512];
    uint8_t broken[512];    // 9 bytes per bond, 4.5KB per axis
};

struct AxisBondsCold {
    float yield_force[512];
    float force[512];       // 8 bytes per bond, 4KB per axis
};
```

The GS iteration loop only touches AxisBondsHot. Force recovery and damage
accumulation touch AxisBondsCold once per substep.

### Correctness Invariant
Pure data layout change. No algorithmic difference. Output must be identical.

---

## Algorithm 5: Warmstarting

### Problem
`solver.cpp:146-149` memsets all lambdas to zero at the start of every substep.
This discards the previous substep's solution. For stable configurations (rock
sitting on ground), the previous solution is an excellent initial guess.

### Approach
Remove the lambda memset. Let lambdas persist across substeps within a frame
AND across frames. Reset lambdas only when bond topology changes (fracture,
zone activation, rebuild).

### Pseudocode
```
// In solver_substep, REMOVE this:
//   memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));

// Lambdas must be INVALIDATED (zeroed) when ANY of:
//   - Bond topology changes (rebuild_bonds, activate_zone, expand_zone)
//   - Compliance values change (material change, damage update)
//   - Rest lengths change (should not happen on regular grid, but guard)
//   - Constraint indexing changes (bonds re-sorted, re-ordered)
//   - Substep count changes (alpha_tilde depends on dt_sub)
//   - Brick re-packing occurs (lambda indices no longer correspond)
//   - Rigid cluster reclassification changes which cells are in band vs cluster

// In rebuild_bonds(), activate_zone(), expand_zone():
//   memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
```

### Expected Effect
For a stable configuration, the first iteration of each substep starts near the
converged solution instead of from zero. Fewer iterations needed for same quality.
The solver should produce equivalent results with fewer iterations (e.g. 2 instead
of 4) or better results with the same iterations.

### Correctness Consideration
Warmstarting changes the iteration trajectory. The converged solution is the same
(same fixed point), but the path to convergence differs. Fragment counts and
fracture patterns may differ slightly because intermediate bond forces differ.
This is expected and acceptable if `fragment_count_delta_pct < 20%`.

### Risk
If the system is unstable or oscillating, warmstarting can amplify oscillation.
Monitor constraint_rms -- if it increases vs cold start, warmstarting is hurting.

---

## Algorithm 6: TGS Schedule (Substep/Iteration Sweep)

### Problem
Current config: 10 substeps x 4 iterations = 40 total GS passes per frame.
Macklin 2019 "Small Steps" shows that more substeps with fewer iterations is
superior for XPBD (better energy conservation, less numerical damping).

### Approach
Test several configurations at fixed total work (40 passes):
- 10 substeps x 4 iterations (current)
- 20 substeps x 2 iterations
- 40 substeps x 1 iteration

### Math
Each substep uses dt_sub = dt_frame / num_substeps.
Each substep runs num_iterations GS passes.

The compliance term is alpha_tilde = compliance / (dt_sub^2).
With smaller dt_sub, alpha_tilde increases, which changes the effective constraint
behavior. But the benefit of more substeps is NOT just "alpha_tilde gets larger."
The real benefit is in the overall discrete integration: smaller timesteps produce
less position-level error per step, better energy conservation, and less numerical
damping in the velocity update (v = (x - x_prev) / dt). This is the core argument
of Macklin 2019.

### Wall-Clock Cost Is NOT Equal
10x4, 20x2, and 40x1 are NOT equal-cost in wall time, even though they all do
40 GS passes. Each substep also runs predict, velocity update, force recovery,
and potentially connectivity/topology checks. These per-substep overheads scale
linearly with substep count. At 40 substeps, predict/velocity run 40 times instead
of 10. This overhead must be measured, not assumed negligible.

### Correctness Consideration
Different substep/iteration ratios produce different physical behavior.
20x2 is NOT identical to 10x4. The comparison must include both performance
(ms/frame) and fidelity (fragment_count_delta_pct, constraint_rms).

---

## Algorithm 7: AVX2 Bond Solve

### Problem
The bond solve inner loop in `solve_bonds_range` is scalar. MSVC does not
auto-vectorize it due to indirect indexing.

### Approach
With lattice-native bonds (Algorithm 3), indices are implicit and sequential.
Process 8 bonds per iteration using AVX2 intrinsics.

### Critical SIMD Constraint: Lane Packing
Same-color bonds within a brick are NOT contiguous in the local index array.
For even-lx +x bonds: local indices are 0, 2, 4, 6 (in one y-z row), then
8+0, 8+2, 8+4, 8+6 (next row), etc. These are strided by 2, not contiguous.

**The naive approach of loading px[base..base+7] does NOT work.** That loads
8 consecutive cells, but only 4 of them (the even-lx ones) are same-color bond
sources. The other 4 are odd-lx cells that belong to a different color.

### Correct +x SIMD Approach
Pack same-color bond data into contiguous SIMD-friendly blocks before solving.
For a single y-z row (fixed ly, lz), even-lx bonds are at lx = 0, 2, 4, 6.
That is only 4 bonds per row -- half an AVX2 register. Two rows fill one register.

Option A: Gather from brick positions using pre-computed index vectors:
```
// Even-lx bonds in one y-z plane:
// ia indices: 0, 2, 4, 6, 8+0, 8+2, 8+4, 8+6 = 0, 2, 4, 6, 8, 10, 12, 14
// ib indices: ia + 1 = 1, 3, 5, 7, 9, 11, 13, 15
__m256i idx_a = _mm256_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14);
__m256i idx_b = _mm256_add_epi32(idx_a, _mm256_set1_epi32(1));
__m256 ax = _mm256_i32gather_ps(brick.px, idx_a, 4);
__m256 bx = _mm256_i32gather_ps(brick.px, idx_b, 4);
```
AVX2 gather is ~12-20 cycles. Acceptable as a first implementation.

Option B (higher performance): Transpose bond data into axis-packed blocks.
Store same-color bonds contiguously so loads are sequential, not gathered.
This requires a different brick memory layout (AoSoA or axis-packed view).
This is the likely final design but is a larger data structure change.

### rsqrt + Newton-Raphson
```
__m256 dist_sq = _mm256_fmadd_ps(dx, dx,
                 _mm256_fmadd_ps(dy, dy,
                 _mm256_mul_ps(dz, dz)));
__m256 y = _mm256_rsqrt_ps(dist_sq);  // 11-bit approx of 1/sqrt
__m256 half_x = _mm256_mul_ps(dist_sq, _mm256_set1_ps(0.5f));
y = _mm256_mul_ps(y, _mm256_fnmadd_ps(half_x, _mm256_mul_ps(y, y),
                                        _mm256_set1_ps(1.5f)));
// y now has ~22-bit accuracy for 1/sqrt(dist_sq)
```

### +y and +z Bonds
Stride is 8 (+y) or 64 (+z). Same-color bond sources are strided in the brick
array. Gather is required for all axes until an axis-packed layout is adopted.

For +y even-ly bonds at fixed (lx, lz): ly = 0, 2, 4, 6.
Local indices: lx + 0*8 + lz*64, lx + 2*8 + lz*64, lx + 4*8 + lz*64, lx + 6*8 + lz*64.
Stride = 16. Only 4 per (lx, lz) pair. Two pairs fill one AVX2 register.

### Design Decision
Gather-based SIMD (Option A) is the initial implementation for benchmarking.
Axis-packed/transposed layout (Option B) is the target for frontier performance
but requires redesigning the brick memory layout. Measure Option A first to
determine whether gather throughput is the bottleneck.

### Correctness Invariant
rsqrt + Newton-Raphson has ~22-bit accuracy vs IEEE sqrt's 24-bit.
The difference is < 1 ULP in the final position correction. For an iterative
solver that converges across multiple passes, this is negligible. But it means
the SIMD path is NOT bit-identical to the scalar path. Compare by
`fragment_count_delta_pct`, not by bit equality.

---

## Algorithm 8: Flat CSR Connectivity

### Problem
`find_regions()` in `connectivity.cpp` builds adjacency as `vector<vector<uint32_t>>`,
allocating one inner vector per cell. For 110K cells, this is tens of thousands of
heap allocations per call.

### Approach
Replace with Compressed Sparse Row (CSR) format: two flat arrays.

### Data Structure
```cpp
struct CSRAdjacency {
    std::vector<uint32_t> neighbors;  // all neighbor indices, concatenated
    std::vector<uint32_t> offsets;    // offsets[i] = start of cell i's neighbors
    // cell i's neighbors: neighbors[offsets[i] .. offsets[i+1])
};
```

### Build (replaces connectivity.cpp:12-16)
```
// Pass 1: count neighbors per cell
counts[total_cells] = {0}
for b = 0 to bonds.count - 1:
    if bonds.broken[b]: continue
    counts[bonds.cell_a[b]]++
    counts[bonds.cell_b[b]]++

// Prefix sum for offsets
offsets[0] = 0
for i = 1 to total_cells:
    offsets[i] = offsets[i-1] + counts[i-1]

// Pass 2: fill neighbors
neighbors.resize(offsets[total_cells])
fill_pos[total_cells] = copy of offsets  // write cursor per cell
for b = 0 to bonds.count - 1:
    if bonds.broken[b]: continue
    a = bonds.cell_a[b]
    b_ = bonds.cell_b[b]
    neighbors[fill_pos[a]++] = b_
    neighbors[fill_pos[b_]++] = a
```

### Memory
Two allocations total (neighbors + offsets), both pre-sized.
No per-cell heap allocation. The `counts` and `fill_pos` arrays can be stack-allocated
or reused across calls.

### BFS
Replace `std::queue<uint32_t>` with a `std::vector<uint32_t>` used as a queue
(push_back for enqueue, index variable for dequeue front). Replace
`std::unordered_map<uint8_t, int>` for material counting with `int counts[256] = {}`.

### Correctness Invariant
Same regions found, same grounded classification, same material assignment.
The only change is allocation pattern, not algorithm.

---

## Algorithm 9: Geometric Multigrid (V-Cycle)

### Problem
Standard XPBD/GS convergence stalls at low frequencies. Long-range force
propagation requires O(N) iterations for an N-wide grid. MGPBD (Li et al. 2025)
shows multigrid eliminates this.

### Approach
On a regular grid, geometric multigrid is straightforward:
- Level 0 (fine): original grid at cell_size
- Level 1 (coarse): 2x coarsened, cell_size * 2
- Level 2: 4x coarsened, cell_size * 4
- ...

### V-Cycle
```
function vcycle(level, x, b):
    // Pre-smooth: few GS iterations on this level
    x = gauss_seidel(level, x, b, num_smooth_iters)

    if level == coarsest:
        return x

    // Compute residual
    r = b - A(level) * x

    // Restrict residual to coarser level
    r_coarse = restrict(r)

    // Solve on coarser level (recursive)
    e_coarse = vcycle(level + 1, zeros, r_coarse)

    // Prolongate correction to this level
    e = prolongate(e_coarse)

    // Apply correction
    x = x + e

    // Post-smooth: few GS iterations
    x = gauss_seidel(level, x, b, num_smooth_iters)

    return x
```

### Restriction (fine -> coarse)
For a regular grid, the restriction operator averages 2x2x2 fine cells into
one coarse cell:
```
coarse_value(cx, cy, cz) = average of fine_value at:
    (2*cx, 2*cy, 2*cz), (2*cx+1, 2*cy, 2*cz),
    (2*cx, 2*cy+1, 2*cz), (2*cx+1, 2*cy+1, 2*cz),
    (2*cx, 2*cy, 2*cz+1), (2*cx+1, 2*cy, 2*cz+1),
    (2*cx, 2*cy+1, 2*cz+1), (2*cx+1, 2*cy+1, 2*cz+1)
```

### Prolongation (coarse -> fine)
Trilinear interpolation from coarse to fine:
```
fine_value(fx, fy, fz) = trilinear_interpolate(coarse_grid, fx/2, fy/2, fz/2)
```

### Multigrid Unknown
The V-cycle solves for a primal displacement correction on each level.
The "unknown" x at each level represents positional corrections to cell positions.
The right-hand side b is the constraint residual (force imbalance).
The operator A(level) is the linearized stiffness matrix of the bond system
at that level.

This is NOT "running coarse-grid fracture physics." It is a standard linear
multigrid solve where each level has a different discretization of the same
elastic operator. Fracture (bond breaking) only happens at the fine level.
Coarse levels exist solely to accelerate convergence of the fine-level solve.

### Coarse-Level Operator Construction
The coarse operator must be constructed as A_c = R * A_f * P (Galerkin
projection), NOT by "scaling bond stiffness by 2^level."

Specifically:
- R is the restriction operator (fine -> coarse, 2x2x2 averaging)
- P is the prolongation operator (coarse -> fine, trilinear interpolation)
- A_f is the fine-level stiffness matrix (implicitly defined by bond constraints)
- A_c = R * A_f * P is the Galerkin coarse operator

For a regular grid with uniform material, A_c can be precomputed once and
reused. For non-uniform material or damage, it must be recomputed locally.

Note: the repo's current bond stiffness law is k(h) = E * h (bonds.cpp:23)
and yield F_y(h) = sqrt(2 * G0 * E * h^3) (bonds.cpp:34). These are
fine-level physical laws. They do NOT define the coarse multigrid operator.
The coarse operator comes from Galerkin projection, not from re-evaluating
the physical law at coarser cell sizes.

MGPBD (Li et al. 2025) uses algebraic multigrid (AMG) which constructs
the coarse operator from the matrix sparsity pattern, not from geometry.
For our regular grid, geometric multigrid with Galerkin projection is
simpler and equivalent for the intact-bond case. Near fracture sites,
the coarse operator must be rebuilt from the current fine-level state.

### Fracture Handling
Broken bonds at the fine level change A_f, which invalidates A_c.
"Lazy setup": rebuild the coarse operator only near cells where bonds
broke since the last rebuild. If no fracture this frame, reuse the
previous hierarchy. This is a local update, not a global rebuild.

### Correctness Consideration
Multigrid changes the convergence path, not the converged solution. The
result after sufficient V-cycles should match the result of many GS
iterations to within float tolerance. Compare via constraint_rms and
fragment_count_delta_pct.

### Open Questions for Implementation
1. Matrix-free vs explicit coarse matrix? Matrix-free avoids storage but
   requires applying R * A_f * P on-the-fly. Explicit stores A_c for reuse.
2. How many smoothing iterations per level? Typically 1-3 pre + 1-3 post.
3. How many levels? For an 8^3 brick: level 0 = 8^3, level 1 = 4^3,
   level 2 = 2^3, level 3 = 1^3 (direct solve). Three coarsening levels.

---

## Algorithm 10: Hybrid Rigid-Deforming Decomposition

### Problem
Most of the active domain is rigid or near-rigid. Only crack tips need per-cell
DOF resolution. Solving 3N DOFs when 6m (m rigid clusters x 6 DOF) would suffice
is waste at the formulation level.

### Approach
Classify cells into a deforming band (near cracks) and rigid clusters (elsewhere).
Solve a mixed system with reduced DOFs.

### Classification
```
function build_damage_band(grid, bonds, hop_distance):
    band = empty set
    // Seed: cells adjacent to broken or high-strain bonds
    for each bond b:
        if bonds.broken[b] or bonds.force[b] > 0.5 * bonds.yield_force[b]:
            band.add(bonds.cell_a[b])
            band.add(bonds.cell_b[b])

    // Expand by k hops
    for hop = 1 to hop_distance:
        new_cells = empty set
        for each cell c in band:
            for each neighbor n of c (via bonds):
                if n not in band:
                    new_cells.add(n)
        band = band union new_cells

    return band
```

### Rigid Cluster Detection
```
function find_rigid_clusters(grid, bonds, band):
    // All active cells NOT in the band are rigid-eligible
    eligible = active_cells - band
    // Connected components of eligible cells (via intact bonds)
    clusters = connected_components(eligible, bonds)
    return clusters
```

### Rigid Cluster State
```cpp
struct RigidCluster {
    uint32_t id;
    std::vector<uint32_t> cell_indices;  // cells in this cluster
    Vec3 com_rest;      // center of mass in rest configuration
    Mat3 inertia_rest;  // inertia tensor in rest config
    float total_mass;

    // State (6 DOF):
    Vec3 translation;   // current COM position
    Vec3 velocity;
    Quat rotation;      // current orientation (or Vec3 angular velocity)
    Vec3 angular_velocity;
};
```

### Position Reconstruction
For cell i in rigid cluster k:
```
r_i = rest_position[i] - cluster_k.com_rest
x_i = cluster_k.translation + rotate(cluster_k.rotation, r_i)
```

### Interface Bond Solve
A bond connecting band cell `a` to rigid cluster cell `b`:
- Cell a: full DOF, position = brick.px[local_a], inv_mass = w_a
- Cell b: rigid DOF, position = cluster.translation + R * r_b

The constraint is C = |x_a - x_b| - d0 (distance constraint).
Let d = x_a - x_b, n = d/|d| (constraint gradient direction).

For cell a (particle DOF): standard XPBD.
  grad_{x_a}(C) = +n
  w_a = 1 / mass_a

For cell b (rigid cluster DOF): the position x_b depends on cluster state q_k.
  Linearized motion: delta_x_b = delta_t_k + delta_omega_k x r_b
  where r_b = R_k * (rest_pos_b - com_rest_k).

  The constraint Jacobian with respect to cluster DOFs is:
    J_b = [n^T, (r_b x n)^T]   (1x6 row vector, for scalar constraint C)

  The rigid-body effective inverse mass (normal-projected) is:
    w_rigid = n^T * (1/M * I_3 + hat(r_b)^T * I_inv * hat(r_b)) * n
            = 1/M + (r_b x n)^T * I_inv * (r_b x n)

  where M = cluster total mass, I_inv = inverse inertia tensor,
  hat(r_b) is the skew-symmetric matrix of r_b.

The full XPBD denominator for this interface bond is:
  denom = w_a + w_rigid + alpha_tilde

The correction delta_lambda is computed as usual:
  delta_lambda = -(C + alpha_tilde * lambda) / denom

Apply corrections:
  Cell a: dx_a = w_a * n * delta_lambda  (same as particle XPBD)
  Cluster k:
    delta_t_k += (1/M) * n * delta_lambda
    delta_omega_k += I_inv * (r_b x n) * delta_lambda

Reference: Catto 2005 "Iterative Dynamics with Temporal Coherence" for the
rigid-body Jacobian formulation. The n-projection is essential -- without it,
the effective mass is dimensionally wrong for a scalar constraint.

### Fallback
If `band_cells / active_cells > 0.8`, the decomposition is not useful.
Fall back to packed explicit mode (Algorithm 2-3).

### Correctness Consideration
This changes the physics. Rigid clusters do not deform internally. If the
rigid assumption is wrong (cluster should be deforming), fracture behavior
changes. The spectral criterion (non-rigid energy below threshold) guards
against this, but it is an approximation. Compare fragment_count_delta_pct
carefully.

### Risk
The interface between rigid clusters and the deforming band is where accuracy
is most sensitive. If the interface bond solve is wrong, forces at the
rigid-deforming boundary will be incorrect, causing either artificial fracture
(too much force) or artificial rigidity (too little).

---

## Summary: File Map

| Algorithm | New Files | Modified Files |
|-----------|-----------|---------------|
| 1. Active Index | - | solver.h, solver.cpp |
| 2. Packed Bricks | solver_brick.h/.cpp | simulation.cpp |
| 3. Lattice Bonds | (in solver_brick) | - |
| 4. Hot/Cold Split | (in solver_brick) | - |
| 5. Warmstarting | - | solver.cpp (remove memset) |
| 6. TGS Schedule | - | simulation.h (config), simulation.cpp |
| 7. AVX2 Solve | solver_simd.h/.cpp | solver_brick.cpp |
| 8. Flat CSR | - | connectivity.cpp |
| 9. Multigrid | solver_multigrid.h/.cpp | simulation.cpp |
| 10. Hybrid Rigid | rigid_cluster.h/.cpp, deform_band.h/.cpp | simulation.cpp |
