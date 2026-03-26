# Data Layout Patterns — Cache, SoA/AoS, Components, Virtual Dispatch

Detailed data layout reference. For compact hot-path rules, see `.claude/rules/hot-path-rules.md`.

## Cache Line Awareness

Modern CPUs fetch memory in 64-byte cache lines. Align hot data structures to cache lines and keep related data together.

**Cache hierarchy (typical modern x86 — measure for your hardware):**
- **L1 Data Cache:** 32-48 KB per core, ~4 cycle latency, ~100 GB/s per core
- **L2 Cache:** 256 KB - 1 MB per core, ~12 cycle latency, ~50 GB/s per core
- **L3 Cache:** 16-64 MB shared, ~40-50 cycle latency
- **Main RAM:** DDR4/DDR5, ~80-100ns latency (~400+ cycles), 40-90 GB/s bandwidth

**Key insight:** L1 hit vs RAM miss is ~100x slower. Cache-friendly layout is the single biggest performance lever after algorithm choice.

**False sharing prevention:**
```cpp
#define CACHE_LINE_SIZE 64

// Prevent false sharing in multi-threaded code
// Without padding: Thread A writes counter -> invalidates Thread B's cache line
alignas(CACHE_LINE_SIZE) struct alignas(64) SharedCounter {
    std::atomic<int> counter;
    char padding[CACHE_LINE_SIZE - sizeof(std::atomic<int>)];
};
// Project example: SolverWorkers uses alignas(64) on phase_, done_count_, quit_
```

## Data Layout Terminology

| Term | Layout | Example |
|------|--------|---------|
| **AoS** | Array of Structures | `struct { float x,y,z; }[]` |
| **AoV** | Array of Vectors | `Vec3[]` (still interleaved: xyzxyzxyz...) |
| **SoA** | Structure of Arrays | `float x[], y[], z[]` (separate streams) |

**Key insight:** AoV != SoA. `std::vector<Vec3>` is AoV (good cache locality) but NOT SIMD-friendly. True SoA uses separate component arrays.

## SoA vs AoS Decision Guide

**Use Structure-of-Arrays (SoA) when:**
- Systems iterate over many entities (100+)
- You need only a few components per system (e.g., solver needs position + mass, not material lookup)
- SIMD vectorization is desired
- **Cache benefit:** 64B cache line fits 16 floats (SoA) vs ~5 Vec3 @ 12B or 4 @ 16B aligned (AoV)

```cpp
// WARNING: This is NOT true SoA for SIMD.
// std::vector<Vec3> is an array-of-vectors (AoV):
//   [x0 y0 z0][x1 y1 z1][x2 y2 z2]...
//
// For true SIMD-friendly SoA, use separate arrays:
//   px[], py[], pz[]
// Project example: SolverState uses px/py/pz/vx/vy/vz/inv_mass
```

**Key distinction:**
- **Array of Vec3** != **Structure of Arrays**
- AoV is fine for scalar loops and cache locality
- True SIMD requires SoA (separate float arrays)

**Use Array-of-Structures (AoS) when:**
- Individual entity lookup is common
- You need most/all components together frequently
- Entity count is small (<100)

**Hybrid Approach (Hot/Cold Data Separation):**

Keep frequently-accessed data (hot) separate from rarely-accessed data (cold):

```cpp
// Hot data — accessed every substep in the solver loop
struct SolverState {
    std::vector<float> px, py, pz;             // position (read/write every substep)
    std::vector<float> prev_px, prev_py, prev_pz; // previous position
    std::vector<float> vx, vy, vz;             // velocity
    std::vector<float> inv_mass;               // inverse mass
    // 10 floats/cell = 40 bytes — fits well in cache
};

// Cold data — accessed only on topology change or damage event
// Material lookup tables, damage history, cell flags
// Stored in VoxelGrid::cells (4 bytes/cell) — separate from solver state
```

## Component Design Guidelines

**Keep components small** — Aim for <64 bytes (one cache line):

```cpp
// Good — compact, fits in cache line
struct VoxelCell {
    uint8_t material_id;  // 1 byte
    uint8_t damage;       // 1 byte
    uint16_t flags;       // 2 bytes
    // 4 bytes total — excellent!
};

// Bad — bloated, wastes cache bandwidth
struct VoxelCellBad {
    uint8_t material_id;
    uint8_t damage;
    uint16_t flags;
    Vec3 world_position;     // Derive from grid index — don't store!
    float cached_yield;      // Derive from material table — don't store!
    std::string debug_name;  // Cold data — separate!
};
```

**Separate by access frequency:**
- Create hot and cold variants
- Systems only load what they need
- Reduces cache pollution

## Virtual Dispatch Policy

Virtual dispatch has its place, but NOT in hot paths:

| Location | Virtual Allowed? | Rationale |
|----------|------------------|-----------|
| GameState, UI layers | Yes | State transitions are rare |
| Per-cell/per-bond loops | No | These run hundreds of thousands of times per frame |
| Per-voxel operations | No | Millions of iterations possible |
| Swappable solvers (serial vs parallel) | Sparingly | Use function pointers + context |

**Measured cost (Casey Muratori):** vtable dispatch ~35 cycles/shape vs switch/table dispatch ~3 cycles/shape (10-15x difference). In per-bond loops processing 800K bonds, this difference alone is the gap between hitting frame budget and missing it by 10x. The ban on virtual dispatch in hot paths is not stylistic — it is a measured 10x+ performance requirement.
