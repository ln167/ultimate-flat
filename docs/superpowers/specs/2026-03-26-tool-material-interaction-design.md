# Tool-Material Interaction Design

## The Vision

Different tools produce fundamentally different fracture behaviors — not because we program "pickaxe does X, drill does Y" but because each tool applies force in a physically different way, and the material's response emerges from the bond physics.

- **Pickaxe**: point contact, impulse → concentrates stress → fine chips
- **Sledgehammer**: broad contact, impulse → distributes stress → large cracks
- **Wedge/Stakes**: line contact, sustained force → stress at crack tips → clean split
- **Drill**: point contact, sustained + removal → clean cylindrical hole
- **Chisel + Hammer**: line contact, impulse + scoring → fracture along scored line

Additionally, materials should respond differently to the same tool:
- **Granite**: isotropic, cracks radially from impact
- **Shale**: layered, breaks along horizontal planes
- **Wood**: fibrous, splits along grain, resists across

And the key management-game insight: since units are commanded, the game knows the tool type *before* the strike. The walk-to-target time is a budget for preparing the geometry (local grid refinement to match the tool's expected fragment scale).

---

## What Exists Today

### Materials (`materials.h`)
```cpp
struct MaterialDef {
    float density;         // kg/m^3
    float stiffness;       // Pa
    float yield_strength;  // Pa
    float fracture_energy; // J/m^2 (G₀) — resolution-invariant
    float friction;
    float damping;
};
```
**Limitation**: Isotropic only. No grain direction. Shale and granite behave identically.

### Tool Interactions (`simulation.h:45-46`)
```cpp
void chisel(int x, int y, int z);              // remove one cell
void apply_force(int x, int y, int z, Vec3 force); // impulse to one cell
```
**Limitation**: No concept of a tool. These are raw primitives — one cell at a time, impulse only, no sustained force, no contact shape. A sledgehammer and a pickaxe would need the caller to manually loop over cells and compute force distribution.

### Bond Yield (`bonds.cpp:28-34`)
```cpp
float derive_yield(uint8_t mat_a, uint8_t mat_b, float cell_size) {
    float G0 = std::min(ma.fracture_energy, mb.fracture_energy);
    float E  = std::min(ma.stiffness, mb.stiffness);
    return std::sqrt(2.0f * G0 * E * cell_size * cell_size * cell_size);
}
```
**Limitation**: Yield is the same regardless of bond direction. A horizontal bond has the same strength as a vertical bond in the same material.

### Grid (`voxel_grid.h`)
```
int dim;           // uniform grid dimension
float cell_size;   // one size everywhere
```
**Limitation**: Uniform resolution. Cannot have fine cells near a pickaxe strike and coarse cells elsewhere. Fragment size is locked to cell_size regardless of tool.

### Force Application (`simulation.cpp:239-242`)
```cpp
Vec3 v = solver_state.get_vel(idx);
v = v + force * solver_state.inv_mass[idx];
solver_state.set_vel(idx, v);
```
**Limitation**: One-shot impulse. Force is gone next frame. No way to model a wedge sitting in a crack exerting continuous pressure.

### What Already Works (No Changes Needed)
- **Crack propagation is emergent**: broken bonds → neighbors bear more load → cascade
- **Connectivity detection**: `find_detached_regions()` detects any shape of fragment
- **Promote/demote**: detached fragments become rigid bodies automatically
- **G₀ scaling**: fracture energy is resolution-invariant — different cell sizes produce consistent physics
- **Damage accumulation**: progressive weakening under sustained sub-yield loads

---

## What Needs to Change

### 1. Tool Model (`src/mfd/tool.h` — NEW FILE)

A tool is not code that says "do X." A tool is a description of how force meets surface. The physics takes it from there.

```cpp
struct ToolDef {
    // Contact geometry — where force is applied
    enum Shape : uint8_t { POINT, DISC, LINE, RECT };
    Shape contact_shape;
    float contact_radius;      // meters (DISC: radius, POINT: 0, LINE: half-length)
    float contact_width;       // meters (RECT width; LINE: 0 for infinitely thin)

    // Force characteristics
    float force_magnitude;     // Newtons total (distributed across contact area)
    Vec3 force_direction;      // relative to strike direction (0,-1,0 = into surface)

    // Interaction mode
    enum Mode : uint8_t {
        IMPULSE,    // one-frame velocity change (hammer, pickaxe)
        SUSTAINED,  // continuous force every frame (wedge, clamp, weight)
        REMOVAL,    // removes material (drill, boring tool)
    };
    Mode mode;

    // REMOVAL mode parameters
    float removal_depth_per_sec; // meters/second of material removed along force direction

    // Fragment scale hint — used for local grid refinement
    // 0 = use current cell_size, >0 = refine to this cell_size near impact
    float fragment_scale;
};
```

Application function — replaces raw `apply_force`/`chisel`:
```cpp
// Apply a tool strike at a world position with given orientation.
// Computes contact cells from tool shape, applies force/removal per mode.
void apply_tool(Simulation& sim, const ToolDef& tool,
                Vec3 world_pos, Vec3 strike_direction);
```

**How it works internally:**
1. Project contact shape onto grid surface (find all cells in the contact area)
2. Distribute `force_magnitude` across contact cells (uniform or weighted by distance from center)
3. Apply based on mode:
   - IMPULSE: `apply_force()` to each contact cell, weighted
   - SUSTAINED: add to `active_forces` list (see below)
   - REMOVAL: `chisel()` cells along force direction up to `removal_depth_per_sec * dt`

**Example tool definitions:**
```cpp
// Pickaxe: narrow point, strong impulse
constexpr ToolDef PICKAXE = {
    .contact_shape = ToolDef::POINT,
    .contact_radius = 0.0f,
    .contact_width = 0.0f,
    .force_magnitude = 15000.0f,       // concentrated on one cell
    .force_direction = {0, -1, 0},
    .mode = ToolDef::IMPULSE,
    .removal_depth_per_sec = 0.0f,
    .fragment_scale = 0.025f,          // refine to 2.5cm for fine chips
};

// Sledgehammer: broad disc, very strong impulse
constexpr ToolDef SLEDGEHAMMER = {
    .contact_shape = ToolDef::DISC,
    .contact_radius = 0.08f,           // 8cm contact circle
    .contact_width = 0.0f,
    .force_magnitude = 50000.0f,       // spread over many cells
    .force_direction = {0, -1, 0},
    .mode = ToolDef::IMPULSE,
    .removal_depth_per_sec = 0.0f,
    .fragment_scale = 0.0f,            // coarse fragments fine — no refinement
};

// Wedge: thin line, sustained outward force
constexpr ToolDef WEDGE = {
    .contact_shape = ToolDef::LINE,
    .contact_radius = 0.10f,           // 10cm long wedge line
    .contact_width = 0.005f,           // 5mm thin
    .force_magnitude = 8000.0f,        // moderate but persistent
    .force_direction = {1, 0, 0},      // pushes outward (perpendicular to line)
    .mode = ToolDef::SUSTAINED,
    .removal_depth_per_sec = 0.0f,
    .fragment_scale = 0.0f,
};

// Drill: narrow point, removes material
constexpr ToolDef DRILL = {
    .contact_shape = ToolDef::POINT,
    .contact_radius = 0.01f,           // 1cm drill bit
    .contact_width = 0.0f,
    .force_magnitude = 2000.0f,        // moderate downward force
    .force_direction = {0, -1, 0},
    .mode = ToolDef::REMOVAL,
    .removal_depth_per_sec = 0.02f,    // 2cm/sec drilling speed
    .fragment_scale = 0.0f,
};
```

**What changes in existing code:**
- `simulation.h`: add `void apply_tool(...)` alongside existing `chisel`/`apply_force` (which remain as low-level primitives)
- `simulation.cpp`: implement `apply_tool()` which calls `chisel`/`apply_force` internally based on tool params
- NEW: `src/mfd/tool.h` — ToolDef struct and predefined tools

### 2. Sustained Forces (`simulation.h` / `simulation.cpp` — MODIFY)

Currently force is a one-frame impulse. Wedges, stakes, clamps, gravity on overhangs — these all need persistent force.

```cpp
struct ActiveForce {
    Vec3 force;              // force vector (Newtons, applied each substep)
    uint32_t cell_index;     // which cell
    uint32_t source_id;      // which tool/entity (for removal)
    int remaining_ticks;     // -1 = until explicitly removed, >0 = countdown
};
```

Add to `Simulation`:
```cpp
std::vector<ActiveForce> active_forces;
uint32_t next_force_id = 1;

uint32_t add_force(uint32_t cell_idx, Vec3 force, int duration_ticks = -1);
void remove_force(uint32_t source_id);
```

In `Simulation::step()`, before each substep, apply all active forces:
```cpp
// NEW: Apply sustained forces
for (auto& af : active_forces) {
    if (af.cell_index < solver_state.count && solver_state.inv_mass[af.cell_index] > 0.0f) {
        // Convert force to velocity change: dv = F * inv_mass * dt
        float im = solver_state.inv_mass[af.cell_index];
        solver_state.vx[af.cell_index] += af.force.x * im * substep_dt;
        solver_state.vy[af.cell_index] += af.force.y * im * substep_dt;
        solver_state.vz[af.cell_index] += af.force.z * im * substep_dt;
    }
}
// Tick down and remove expired
active_forces.erase(
    std::remove_if(active_forces.begin(), active_forces.end(),
        [](ActiveForce& f) { return f.remaining_ticks > 0 && --f.remaining_ticks == 0; }),
    active_forces.end());
```

**What changes:**
- `simulation.h`: add `ActiveForce` struct, `active_forces` vector, `add_force`/`remove_force` methods
- `simulation.cpp`: apply active forces at the start of each substep in `step()`

### 3. Anisotropic Materials (`materials.h`, `bonds.cpp` — MODIFY)

Add grain direction and anisotropy to MaterialDef:

```cpp
struct MaterialDef {
    float density;
    float stiffness;
    float yield_strength;
    float fracture_energy;     // G₀ along weakest direction
    float friction;
    float damping;
    Vec3 grain_direction;      // {0,0,0} = isotropic. {0,1,0} = horizontal layers.
    float anisotropy_ratio;    // 1.0 = isotropic. 0.3 = cross-grain bonds are 30% as strong.
};
```

In `derive_yield()`, scale by how aligned the bond is with the grain:
```cpp
float derive_yield(uint8_t mat_a, uint8_t mat_b, float cell_size,
                   Vec3 bond_direction) {  // NEW parameter
    const auto& ma = get_material(static_cast<MaterialId>(mat_a));
    // ... existing G₀ formula gives base yield ...
    float base = std::sqrt(2.0f * G0 * E * cell_size * cell_size * cell_size);

    // Anisotropy: bonds aligned with grain are full strength.
    // Bonds perpendicular to grain are scaled by anisotropy_ratio.
    float alignment = std::abs(dot(bond_direction, ma.grain_direction));
    // alignment: 1.0 = parallel to grain, 0.0 = perpendicular
    // yield: perpendicular = base * ratio, parallel = base
    float scale = ma.anisotropy_ratio + (1.0f - ma.anisotropy_ratio) * alignment;
    return base * scale;
}
```

**Material examples:**
```cpp
// Granite — isotropic, tough
{2700, 6e7f, 1.5e7f, 60000.0f, 0.7f, 0.1f, {0,0,0}, 1.0f}

// Shale — layered horizontally, breaks along layers easily
{2400, 3e7f, 5e6f, 20000.0f, 0.5f, 0.3f, {0,1,0}, 0.25f}
// Cross-layer bonds are 25% strength → breaks in flat sheets

// Wood — grain along Z, splits along grain
{600, 1.2e7f, 5e6f, 52000.0f, 0.5f, 0.2f, {0,0,1}, 0.15f}
// Cross-grain bonds are 15% strength → splits cleanly along grain

// Sandstone — weakly layered
{2200, 2e7f, 3e6f, 15000.0f, 0.6f, 0.4f, {0,1,0}, 0.6f}
// 60% cross-layer strength → some layering but not extreme
```

**What changes:**
- `materials.h`: add `grain_direction` and `anisotropy_ratio` to `MaterialDef`, update MATERIAL_TABLE
- `bonds.h`: update `derive_yield` signature to accept bond direction
- `bonds.cpp`: compute bond direction from cell positions, pass to `derive_yield`, use anisotropy scaling
- `damage.cpp`: `effective_bond_yield` needs the same anisotropy scaling
- `generate_bonds()` in `bonds.cpp`: compute bond direction (trivial — it's the axis direction `dx/dy/dz`)

### 4. Local Grid Refinement (`voxel_grid.h/cpp` — MODIFY, new logic)

The management-game timing advantage: command issued → unit walks → arrives → strikes. During the walk, refine the grid at the impact point to match the tool's `fragment_scale`.

**Architecture decision**: rather than a full octree (massive rewrite), use **in-place cell subdivision** within the existing uniform grid. This works because:
- The grid is already a dense 3D array
- Refinement means replacing one coarse cell with a sub-grid of finer cells
- G₀ scaling ensures the finer cells have correct physics
- After fragments settle, coarsen back

**Approach: Refinement Zones**

```cpp
struct RefinementZone {
    Int3 center;              // grid-space center of zone
    int radius;               // cells from center
    float target_cell_size;   // desired cell size in zone
    int subdivision;          // 2 = each cell becomes 2x2x2 = 8 cells
};
```

When a tool command is issued with `fragment_scale > 0`:
1. Compute the impact region in grid space
2. For each cell in region: subdivide into `(current_cell_size / target_cell_size)^3` sub-cells
3. This expands the grid locally (the grid becomes non-uniform)
4. Rebuild bonds (now some bonds connect cells of different sizes — G₀ handles this correctly)
5. After fracture settles and fragments are promoted, coarsen empty/undamaged areas back

**The hard part**: a non-uniform grid. Options:

**Option A — Sparse block map**: Replace the dense 3D array with a hashmap of small fixed-size blocks (e.g., 4x4x4). Each block has its own cell_size. Blocks can coexist at different resolutions. Bonds connect cells across block boundaries.

**Option B — Grid replacement**: When refinement is needed, create a NEW higher-resolution grid covering the region, copy data in (subdividing), run the simulation, then merge results back. The rest of the world stays at original resolution.

**Option C — Deferred**: Keep uniform grid for now. Accept that fragment size = cell_size. The tool model, sustained forces, and anisotropy all work at any resolution. Grid refinement is the one piece that can be added later WITHOUT changing any other system — it just changes what data the solver operates on, not how the solver works.

**Recommendation**: Option C for now. The tool model, sustained forces, and anisotropy are the interaction-mode changes that make tools feel different. Grid refinement makes fragments *smaller*, but the tool interactions are the core gameplay difference. And critically: every other system (tools, anisotropy, sustained forces, solver, bonds) works identically regardless of grid resolution. When refinement is added, nothing else changes.

This is NOT "do it later" — it's recognizing that the tool physics is the first-order effect (a pickaxe and sledgehammer already produce different crack patterns at the same resolution) and fragment size refinement is a second-order visual enhancement. The interface for it (`fragment_scale` in ToolDef) is designed now; the implementation is sequenced correctly.

---

## Interaction Experiments This Enables

With tools + sustained forces + anisotropy, the playground can run these scenarios:

### Experiment 1: Pickaxe vs Sledgehammer on Granite
- Same block, same material. Pickaxe → small localized damage. Sledgehammer → wide crack network.
- **Emergent**: the force distribution pattern creates different stress fields.

### Experiment 2: Stakes Splitting a Boulder
- Place 3 wedges in a line across a boulder (SUSTAINED mode)
- Each wedge applies outward force every frame
- Crack propagates between wedge points → boulder splits along the line
- **Emergent**: stress concentration at crack tips drives propagation.

### Experiment 3: Shale vs Granite Same Tool
- Pickaxe strike on shale → breaks in flat layers (horizontal bonds are weak)
- Pickaxe strike on granite → radial cracks (isotropic)
- **Emergent**: anisotropic bond strength guides crack direction.

### Experiment 4: Drill + Wedge Combo
- Drill holes in a line (REMOVAL mode → cells removed)
- Insert wedges in holes (SUSTAINED mode → outward force)
- Rock splits along drill line (real quarrying technique)
- **Emergent**: holes concentrate stress, wedges propagate cracks.

### Experiment 5: Overhang Collapse
- Carve underside of a cliff (chisel/drill)
- Gravity (sustained force from solver) loads the unsupported overhang
- When enough bonds break from weight alone → overhang collapses
- **Emergent**: solver already applies gravity; damage accumulation weakens overstressed bonds.

---

## Implementation Order

1. **Tool model** (`tool.h`, `apply_tool` in simulation) — defines how tools interact
2. **Sustained forces** (`ActiveForce` in simulation) — enables wedges, weight, clamps
3. **Anisotropic materials** (materials.h, bonds.cpp, damage.cpp) — enables shale, wood
4. **Experiments** — test scenes exercising each interaction mode
5. **Grid refinement** — when fragment *size* visual quality matters (after interaction modes are validated)

Each step produces working, testable software. Each step's code is production-quality — no hacks, no placeholders. Step 5 can come in its own sprint without touching any code from steps 1-4.

---

## Files Changed

| Action | File | What Changes |
|--------|------|-------------|
| CREATE | `src/mfd/tool.h` | ToolDef struct, predefined tools, `apply_tool()` declaration |
| CREATE | `src/mfd/tool.cpp` | `apply_tool()` implementation — contact geometry, force distribution |
| MODIFY | `src/mfd/materials.h` | Add `grain_direction`, `anisotropy_ratio` to MaterialDef |
| MODIFY | `src/mfd/bonds.h` | Update `derive_yield` signature (add bond_direction) |
| MODIFY | `src/mfd/bonds.cpp` | Anisotropy scaling in `derive_yield`, compute bond direction in `generate_bonds` |
| MODIFY | `src/mfd/damage.cpp` | Anisotropy scaling in `effective_bond_yield` |
| MODIFY | `src/mfd/simulation.h` | Add `ActiveForce`, `active_forces`, `add_force`/`remove_force`, `apply_tool` |
| MODIFY | `src/mfd/simulation.cpp` | Apply sustained forces in step loop, implement `apply_tool` |
| MODIFY | `CMakeLists.txt` | Add `tool.cpp` to mfd library |
| CREATE | `tests/test_tools.cpp` | Interaction experiments as automated tests |
| MODIFY | `tests/CMakeLists.txt` | Add `test_tools.cpp` |
