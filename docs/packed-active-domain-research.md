# Packed Active-Domain Solver Design
## Data-Oriented Architecture for the MFD Bond Solver

---

## 1. The Problem

The solver operates on a global grid (48^3 = 110K cells) with sparse activity (~1K cells
in an interaction zone). Position arrays are 110K elements. Predict/velocity loops iterate
all 110K cells. Bond data uses generic edge lists with indices into these large arrays.

Measured: BM_SolverSubstep_Zone shows near-flat times (836.68us at r=4/1305 bonds to
1000.98us at r=12/25025 bonds). Source: baseline_2026-03-27.json. The time is dominated
by per-cell overhead, not per-bond work.

---

## 2. Packed Active Brick Domain

### Concept
Decompose the active region into dense, fixed-size bricks (8x8x8 = 512 cells).
Each brick has structured local indexing: cell (lx, ly, lz) maps to
`lx + ly*8 + lz*64`. Only bricks containing active cells are allocated and solved.
Inactive cells within a brick are marked via an occupancy mask (64-byte bitmask).

```
Global grid (110K cells, ~1K active)
    | identify active bricks (those overlapping the interaction zone)
Per-brick structured arrays (512 cells each, occupancy-masked)
    | interior bonds: implicit by local index + axis stride
    | boundary bonds: explicit cross-brick references
    | solve (predict, bond solve, velocity update) per brick
Per-brick arrays (updated)
    | write back to global grid
```

**Why bricks, not arbitrary compaction:** An arbitrary `active_cells[]` list with a
random `global_to_local` remap does NOT preserve spatial structure. After remapping,
cell i+1 in the compact array is NOT the +x neighbor of cell i -- it is just the next
cell in some arbitrary order. Lattice-native implicit bonds (Section 3) REQUIRE
structured spatial indexing. Dense bricks provide this: within an 8^3 brick, the +x
neighbor of local cell i IS local cell i+1 (for x < 7). This is the critical
architectural distinction.

### Sizing

| Brick Config | Data per Brick | Fits In |
|:------------:|:-:|---|
| 1 brick (512 cells) | 20KB solver state | L1 (48KB) |
| 2 bricks (1024 cells) | 40KB | L1 |
| 8 bricks (4096 cells) | 160KB | L2 (1MB) |
| 20 bricks (10K cells) | 400KB | L2 |

At typical zone sizes (1K-4K active cells = 2-8 bricks), per-brick data fits L1.

### Implementation
```cpp
struct SolverBrick {
    // Structured local arrays (512 cells, 8x8x8)
    float px[512], py[512], pz[512];         // positions
    float prev_px[512], prev_py[512], prev_pz[512];
    float vx[512], vy[512], vz[512];         // velocities
    float inv_mass[512];                     // 0 for inactive/masked cells
    uint64_t occupancy[8];                   // 512-bit occupancy mask

    // Brick location in global grid
    int origin_x, origin_y, origin_z;        // global coords of (0,0,0) corner
};
```

Build on zone activation. Predict/velocity loops iterate only allocated bricks,
skip masked cells via occupancy check.

---

## 3. Lattice-Native Bond Storage

### Current Storage (Generic Edge List)

Per bond: `cell_a` (4B) + `cell_b` (4B) + `rest_distance` (4B) + `compliance` (4B) +
`yield_force` (4B) + `lambda` (4B) + `force` (4B) + `broken` (1B) = 29 bytes

Bond data is sorted by color (bonds.cpp:138), but within each color, endpoint order
follows the grid traversal (z-major). `cell_a` and `cell_b` are arbitrary indices into
the global grid array.

### Lattice-Native Storage

Within a structured brick (8x8x8), the three bond axes have fixed topology:
- +x bond at local cell i connects to local cell i+1 (for lx < 7)
- +y bond at local cell i connects to local cell i+8 (for ly < 7)
- +z bond at local cell i connects to local cell i+64 (for lz < 7)

Boundary bonds (lx=7, ly=7, or lz=7) connect to cells in adjacent bricks and
require explicit cross-brick references -- they cannot use implicit indexing.

Per-cell, per-axis fields:
```cpp
struct BondField {
    float lambda;      // 4B -- hot (every iteration)
    float compliance;  // 4B -- hot (every iteration)
    uint8_t broken;    // 1B -- hot (could be bitfield for tighter packing)
    // --- cold (once per substep or on fracture) ---
    float yield_force; // 4B
    float force;       // 4B
};

// Three fields per active cell:
BondField x_bonds[active_count];  // +x axis bonds
BondField y_bonds[active_count];  // +y axis bonds
BondField z_bonds[active_count];  // +z axis bonds
```

Eliminated fields:
- `cell_a`, `cell_b` -- implicit from array index + axis stride
- `rest_distance` -- constant (cell_size), stored once globally

### Benefits
- Endpoints are implicit: zero index storage, zero gather/scatter for indices
- Sequential memory access within each axis (stream through x_bonds linearly)
- Color partitioning becomes trivial: x_bonds at even indices = color 0, odd = color 1, etc.
- SIMD: load 8 consecutive lambdas, 8 consecutive compliances, 8 pairs of positions
  at fixed stride -- all sequential, no `_mm256_i32gather_ps` needed

### Requirements
- Implicit indexing is only valid within structured bricks. Bonds crossing brick
  boundaries must store explicit neighbor references.
- Cells removed from the grid (fractured away) are handled by the occupancy mask
  within their brick. The `broken` field marks bonds to removed cells.
- Interior bonds (both endpoints in same brick, ~75% of total): implicit, sequential.
- Boundary bonds (cross-brick, ~25% of total): explicit, handled separately.

---

## 4. Hot/Cold Data Split

### Current: All Bond Fields Interleaved
Every bond iteration touches: lambda (4B) + compliance (4B) + broken (1B).
But also loads (from same cache lines): yield_force (4B) + force (4B) + cell_a (4B) +
cell_b (4B) + rest_distance (4B) = 25 bytes of cold data alongside 9 bytes of hot data.

### Split Layout
**Hot arrays** (touched every GS iteration):
- `lambda[bond_count]` -- 4B per bond
- `compliance[bond_count]` -- 4B per bond
- `broken[bond_count]` -- 1B per bond (or bitfield)

**Cold arrays** (touched once per substep for force recovery / damage):
- `yield_force[bond_count]` -- 4B per bond
- `force[bond_count]` -- 4B per bond

With lattice-native storage, the hot data per active cell per axis = 9 bytes.
For 1K active cells x 3 axes = 27KB of hot bond data. Fits L1 (48KB).

---

## 5. Brick/Tile Decomposition

For scaling beyond ~10K active cells (when packed domain exceeds L2), subdivide
the active domain into fixed-size bricks.

### Brick Size: 8x8x8 = 512 cells
- 512 cells x 40 bytes solver state = 20KB (fits L1)
- Interior bonds (cells whose neighbors are all within the brick): ~75% of bonds
- Boundary bonds (cross brick edges): ~25%

### Solving
1. Interior bonds (~75%): solved per-brick with zero inter-brick synchronization
2. Boundary bonds (~25%): require ownership rules to avoid write conflicts. Multiple
   same-color bricks may share boundary cells at faces, edges, and corners. Options:
   - Per-face phasing (6 phases for 6 face directions, like the existing 6-color scheme)
   - Ownership assignment (each shared cell is owned by one brick, others read-only)
   - Halo/ghost cells (each brick has read-only copies of neighbor boundary cells,
     corrections averaged after solve)
   The correct scheduling depends on the brick size and coloring scheme. A simple
   2-color checkerboard is NOT sufficient when shared edge/corner cells exist.

### Prior Art
- OpenVDB: 8^3 leaf nodes (Museth, 2013)
- SPGrid: Morton-encoded virtual-memory pages (Setaluri et al., SIGGRAPH Asia 2014)
- Noita: 64x64 dirty-rect chunks for 2D pixel physics
- Unity DOTS: 16KB archetype chunks

### When To Implement
Not needed at current scale (1K active cells fits L1 without tiling).
Add when active domains regularly exceed ~10K cells.

---

## 6. Prior Art Summary

| System | Technique | Relevance |
|--------|-----------|-----------|
| Unity DOTS | 16KB chunks, only iterate active archetypes | Architectural model for packed domain |
| SPGrid | Virtual-memory sparse grid, Morton encoding, stencil offsets | Regular-grid sparse solver on CPU |
| OpenVDB | 8^3 leaf nodes, hierarchical topology | Brick decomposition prior art |
| Noita | 64x64 dirty-rect chunks | 2D production packed-domain physics |
| Bullet 3 | Batched constraints, graph coloring, configurable batch size | Constraint batching |
| MGPBD | Algebraic multigrid on XPBD, regular grid coarsening | Multigrid on packed bricks |
| Fratarcangeli 2016 | Parallel randomized GS for soft bodies | Colored GS analysis |

---

## 7. Implementation Order

**Phased approach, each step benchmarkable:**

1. **Active cell index** (minimal change to existing code: add `active_cells[]` to
   SolverState, iterate only active cells in predict/velocity loops. Does NOT change
   bond storage or enable implicit indexing, but eliminates the flat substep floor.)
2. **Brick structure** (introduce 8^3 SolverBrick with structured local indexing +
   occupancy mask. Per-brick compact position arrays. This is the prerequisite for
   lattice-native bonds.)
3. **Lattice-native interior bonds** (three per-cell bond fields with implicit endpoints
   within each brick. Interior bonds only -- boundary bonds stay explicit.)
4. **Boundary bond handling** (cross-brick bond storage, ownership rules or halo cells)
5. **Hot/cold split** (separate lambda+compliance from yield+force within bond fields)
6. **Multigrid hierarchy** (geometric coarsening of brick structure, V-cycle with
   colored GS smoother)

Step 1 can be done immediately on the existing code structure. Steps 2-4 are the
architectural rework. Step 1 is worth doing first because it directly addresses the
measured flat substep floor and validates the hypothesis before the larger refactor.
