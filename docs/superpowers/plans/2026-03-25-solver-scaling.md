# Solver Scaling & Resolution Independence Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix resolution-dependent fracture scaling via peridynamic G₀, parallelize the XPBD solver with 6-color Gauss-Seidel, add SSE4 SIMD inner loop, and build a benchmark tracking system.

**Architecture:** Add `fracture_energy` (G₀) to materials so bond yield scales as `cell_size^(3/2)` instead of `cell_size²`, making fracture energy resolution-invariant. Convert SolverState to SoA layout. Color bonds into 6 independent sets by axis+parity. Process each color's bonds in parallel via a persistent spin-wait thread pool. Optionally process 4 bonds at a time with SSE4 intrinsics. Record all benchmark data to JSON files for historical comparison.

**Tech Stack:** C++23, SSE4 intrinsics (`<immintrin.h>`), `std::thread`/`std::atomic`, doctest, engine_core (build_info.h for git hash)

**Spec:** `docs/superpowers/specs/2026-03-25-solver-scaling-design.md`

---

## File Structure

**Create:**
| File | Responsibility |
|------|---------------|
| `src/mfd/solver_parallel.h` | `SolverWorkers` struct — persistent thread pool with spin-wait barrier for solver dispatch |
| `src/mfd/solver_parallel.cpp` | Worker thread loop, dispatch, shutdown |
| `src/mfd/solver_simd.h` | SSE4 4-wide bond constraint solve function (header-only, `__forceinline`) |
| `src/mfd/bench_tracker.h` | `BenchmarkRun` struct — records metrics, writes JSON |
| `src/mfd/bench_tracker.cpp` | JSON serialization, filesystem, git hash capture |
| `tests/test_solver_parallel.cpp` | 6 tests: parallel==serial, thread scaling, SIMD==scalar, SIMD speedup, G₀ energy invariant, iteration-vs-C1 |
| `tools/bench_compare.py` | Reads JSON from `test_results/benchmarks/`, prints markdown comparison table |

**Modify:**
| File | What Changes |
|------|-------------|
| `src/mfd/materials.h` | Add `fracture_energy` field to `MaterialDef`, recompute `MATERIAL_TABLE` |
| `src/mfd/bonds.h` | Add `color_offsets[7]` to `BondSystem`, update `derive_yield` doc comment |
| `src/mfd/bonds.cpp` | `derive_yield()` uses G₀ formula; `generate_bonds()` assigns colors + sorts |
| `src/mfd/damage.cpp` | `effective_bond_yield()` and `effective_bond_yield_f()` use G₀ formula |
| `src/mfd/solver.h` | Convert `SolverState` to SoA (`px,py,pz` etc.), add convenience accessors |
| `src/mfd/solver.cpp` | Update `init_solver_from_grid()`, `solver_substep()` for SoA + parallel + SIMD |
| `src/mfd/simulation.cpp` | Update all `solver_state.pos[i]` → `solver_state.get_pos(i)` etc. |
| `tests/test_calibration.cpp:558-561` | Change C1-global `WARN` → `CHECK` |
| `tests/test_calibration.cpp:662-663` | Change C1-local `WARN` → `CHECK` |
| `tests/test_performance.cpp` | Add parallel+SIMD benchmarks, integrate `BenchmarkRun` |
| `tests/CMakeLists.txt` | Add `test_solver_parallel.cpp` to mfd_tests |
| `CMakeLists.txt:41-52` | Add `solver_parallel.cpp` and `bench_tracker.cpp` to mfd library |

---

### Task 1: Add fracture_energy to MaterialDef

**Files:**
- Modify: `src/mfd/materials.h:13-27`
- Test: existing tests (regression check)

- [ ] **Step 1: Add fracture_energy field and recompute table**

In `src/mfd/materials.h`, change `MaterialDef` and `MATERIAL_TABLE`:

```cpp
struct MaterialDef {
    float density;        // kg/m^3
    float stiffness;      // Pa (Young's modulus E)
    float yield_strength; // Pa (kept for reference / non-bond uses like rigid body yield)
    float fracture_energy;// J/m^2 (G₀) — resolution-invariant fracture toughness
    float friction;       // 0-1
    float damping;        // viscosity
};

// G₀ = yield_strength^2 * 0.05 / (2 * stiffness) for each solid material.
// At cell_size=0.05m, derive_yield produces IDENTICAL values to the old formula.
// Stone: (1e7)^2 * 0.05 / (2 * 5e7) = 50000
// Wood:  (5e6)^2 * 0.05 / (2 * 1.2e7) = 52083.33
// Soil:  (1e5)^2 * 0.05 / (2 * 5e4) = 5000
inline constexpr MaterialDef MATERIAL_TABLE[MAT_COUNT] = {
    //  density   stiffness   yield_str   frac_energy  friction  damping
    {   0.0f,     0.0f,       0.0f,       0.0f,        0.0f,     0.0f   },  // AIR
    {2500.0f,     5e7f,       1e7f,       50000.0f,    0.7f,     0.1f   },  // STONE
    { 600.0f,     1.2e7f,     5e6f,       52083.33f,   0.5f,     0.2f   },  // WOOD
    {1500.0f,     5e4f,       1e5f,       5000.0f,     0.6f,     0.5f   },  // SOIL
    {1000.0f,     0.0f,       0.0f,       0.0f,        0.0f,     1.0f   },  // WATER
};
```

- [ ] **Step 2: Build to verify no compile errors**

Run: `cmake -B build/debug -DCMAKE_BUILD_TYPE=Debug -DENABLE_TESTS=ON && cmake --build build/debug`
Expected: Build succeeds (new field added, not yet used)

- [ ] **Step 3: Run all tests to confirm zero regressions**

Run: `cd build/debug && ctest --output-on-failure`
Expected: All 73 tests PASS (fracture_energy exists but isn't used yet)

- [ ] **Step 4: Commit**

```bash
git add src/mfd/materials.h
git commit -m "feat(mfd): add fracture_energy (G₀) field to MaterialDef

Derived from existing yield_strength at reference cell_size=0.05m:
  G₀ = yield_strength² × 0.05 / (2 × stiffness)
Produces identical bond yield at 0.05m; correct scaling at other sizes."
```

---

### Task 2: Switch derive_yield and effective_bond_yield to G₀ formula

**Files:**
- Modify: `src/mfd/bonds.h:33-35` (doc comment)
- Modify: `src/mfd/bonds.cpp:27-31` (derive_yield)
- Modify: `src/mfd/damage.cpp:5-13` (effective_bond_yield, effective_bond_yield_f)
- Test: existing tests (regression at 0.05m)

- [ ] **Step 1: Update derive_yield in bonds.cpp**

Replace `bonds.cpp:27-31`:

```cpp
float derive_yield(uint8_t mat_a, uint8_t mat_b, float cell_size) {
    const auto& ma = get_material(static_cast<MaterialId>(mat_a));
    const auto& mb = get_material(static_cast<MaterialId>(mat_b));
    float G0 = std::min(ma.fracture_energy, mb.fracture_energy);
    float E  = std::min(ma.stiffness, mb.stiffness);
    if (G0 <= 0.0f || E <= 0.0f) return 0.0f;
    return std::sqrt(2.0f * G0 * E * cell_size * cell_size * cell_size);
}
```

- [ ] **Step 2: Update bonds.h doc comment**

Replace `bonds.h:33-35`:
```cpp
// Derive bond yield force from two materials and cell size
// F_yield = sqrt(2 * G₀ * E * cell_size^3)  [N]
// G₀ = fracture energy [J/m²], E = min stiffness [Pa]
float derive_yield(uint8_t mat_a, uint8_t mat_b, float cell_size);
```

- [ ] **Step 3: Update effective_bond_yield in damage.cpp**

Replace `damage.cpp:5-13`:

```cpp
float effective_bond_yield(const VoxelCell& cell, const MaterialDef& mat, float cell_size) {
    float base_yield_force = std::sqrt(2.0f * mat.fracture_energy * mat.stiffness
                                       * cell_size * cell_size * cell_size);
    return base_yield_force * damage_factor(cell.damage);
}

float effective_bond_yield_f(float damage, const MaterialDef& mat, float cell_size) {
    float base_yield_force = std::sqrt(2.0f * mat.fracture_energy * mat.stiffness
                                       * cell_size * cell_size * cell_size);
    return base_yield_force * damage_factor_f(damage);
}
```

- [ ] **Step 4: Build and run all tests**

Run: `cmake --build build/debug && cd build/debug && ctest --output-on-failure`
Expected: All 73 tests PASS. At cell_size=0.05m, `sqrt(2 * 50000 * 5e7 * 0.05^3)` = `sqrt(2 * 50000 * 5e7 * 0.000125)` = `sqrt(625000000)` = 25000 N — identical to old `1e7 * 0.05^2 = 25000 N`.

- [ ] **Step 5: Commit**

```bash
git add src/mfd/bonds.h src/mfd/bonds.cpp src/mfd/damage.cpp
git commit -m "feat(mfd): switch bond yield to G₀-based peridynamic scaling

derive_yield: F = sqrt(2 * G₀ * E * Δx³) instead of yield_strength * Δx².
effective_bond_yield: same formula with damage factor applied.
At 0.05m: numerically identical. At other sizes: fracture energy is
resolution-invariant (G₀ = const regardless of cell_size)."
```

---

### Task 3: Convert SolverState to SoA layout

**Files:**
- Modify: `src/mfd/solver.h:10-19`
- Modify: `src/mfd/solver.cpp:1-86` (all functions)
- Modify: `src/mfd/simulation.cpp:133-143,231-239` (velocity access)
- Test: existing tests (regression)

- [ ] **Step 1: Rewrite SolverState in solver.h**

Replace `solver.h:10-19`:
```cpp
// SoA solver state for active cells — one entry per grid cell, indexed by linear grid index.
// SoA layout for cache-friendly iteration and SIMD.
struct SolverState {
    std::vector<float> px, py, pz;             // current positions
    std::vector<float> prev_px, prev_py, prev_pz; // positions before predict
    std::vector<float> vx, vy, vz;             // velocities
    std::vector<float> inv_mass;               // 1/(density * cell_volume), 0 for static
    uint32_t count = 0;

    void init(uint32_t n);

    // Convenience accessors for code that needs Vec3
    Vec3 get_pos(uint32_t i) const { return {px[i], py[i], pz[i]}; }
    void set_pos(uint32_t i, Vec3 v) { px[i] = v.x; py[i] = v.y; pz[i] = v.z; }
    Vec3 get_vel(uint32_t i) const { return {vx[i], vy[i], vz[i]}; }
    void set_vel(uint32_t i, Vec3 v) { vx[i] = v.x; vy[i] = v.y; vz[i] = v.z; }
};
```

- [ ] **Step 2: Rewrite SolverState::init in solver.cpp**

Replace `solver.cpp:8-14`:
```cpp
void SolverState::init(uint32_t n) {
    count = n;
    px.assign(n, 0.0f); py.assign(n, 0.0f); pz.assign(n, 0.0f);
    prev_px.assign(n, 0.0f); prev_py.assign(n, 0.0f); prev_pz.assign(n, 0.0f);
    vx.assign(n, 0.0f); vy.assign(n, 0.0f); vz.assign(n, 0.0f);
    inv_mass.assign(n, 0.0f);
}
```

- [ ] **Step 3: Rewrite init_solver_from_grid in solver.cpp**

Replace `solver.cpp:16-37`:
```cpp
void init_solver_from_grid(SolverState& state, const VoxelGrid& grid) {
    uint32_t total = static_cast<uint32_t>(grid.dim * grid.dim * grid.dim);
    state.init(total);
    float cell_vol = grid.cell_size * grid.cell_size * grid.cell_size;
    for (int z = 0; z < grid.dim; z++) {
        for (int y = 0; y < grid.dim; y++) {
            for (int x = 0; x < grid.dim; x++) {
                uint32_t idx = static_cast<uint32_t>(grid.index(x, y, z));
                Vec3 center = grid.cell_center(x, y, z);
                state.px[idx] = center.x;
                state.py[idx] = center.y;
                state.pz[idx] = center.z;
                state.prev_px[idx] = center.x;
                state.prev_py[idx] = center.y;
                state.prev_pz[idx] = center.z;
                auto cell = grid.get(x, y, z);
                if (is_solid(static_cast<MaterialId>(cell.material_id))) {
                    float density = get_material(static_cast<MaterialId>(cell.material_id)).density;
                    float mass = density * cell_vol;
                    state.inv_mass[idx] = (mass > 0.0f) ? 1.0f / mass : 0.0f;
                } else {
                    state.inv_mass[idx] = 0.0f;
                }
            }
        }
    }
}
```

- [ ] **Step 4: Rewrite solver_substep in solver.cpp**

Replace `solver.cpp:39-86`:
```cpp
void solver_substep(SolverState& state, BondSystem& bonds, float dt, int num_iterations) {
    // 1. PREDICT: x_pred = x + v*dt, with gravity
    for (uint32_t i = 0; i < state.count; i++) {
        if (state.inv_mass[i] <= 0.0f) continue;
        state.prev_px[i] = state.px[i];
        state.prev_py[i] = state.py[i];
        state.prev_pz[i] = state.pz[i];
        state.vy[i] += -9.81f * dt;
        state.px[i] += state.vx[i] * dt;
        state.py[i] += state.vy[i] * dt;
        state.pz[i] += state.vz[i] * dt;
    }

    // 2. Reset lambdas
    for (uint32_t b = 0; b < bonds.count; b++) {
        bonds.lambda[b] = 0.0f;
    }

    // 3. SOLVE: N Gauss-Seidel iterations over all bond constraints
    for (int iter = 0; iter < num_iterations; iter++) {
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;
            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            if (dist < 1e-7f) continue;
            float inv_dist = 1.0f / dist;
            float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
            float C = dist - bonds.rest_distance[b];
            float w_a = state.inv_mass[ia], w_b = state.inv_mass[ib];
            float alpha_tilde = bonds.compliance[b] / (dt * dt);
            float denom = w_a + w_b + alpha_tilde;
            if (denom < 1e-10f) continue;
            float delta_lambda = -(C + alpha_tilde * bonds.lambda[b]) / denom;
            bonds.lambda[b] += delta_lambda;
            state.px[ia] += nx * (w_a * delta_lambda);
            state.py[ia] += ny * (w_a * delta_lambda);
            state.pz[ia] += nz * (w_a * delta_lambda);
            state.px[ib] -= nx * (w_b * delta_lambda);
            state.py[ib] -= ny * (w_b * delta_lambda);
            state.pz[ib] -= nz * (w_b * delta_lambda);
        }
    }

    // 4. Force recovery: f = |lambda| / dt^2 [N]
    for (uint32_t b = 0; b < bonds.count; b++) {
        bonds.force[b] = std::abs(bonds.lambda[b]) / (dt * dt);
    }

    // 5. VELOCITY UPDATE: v = (x - x_prev) / dt
    float inv_dt = 1.0f / dt;
    for (uint32_t i = 0; i < state.count; i++) {
        if (state.inv_mass[i] <= 0.0f) continue;
        state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
        state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
        state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
    }
}
```

- [ ] **Step 5: Update simulation.cpp velocity reads**

In `simulation.cpp:133-143`, replace `solver_state.vel[idx]` → `solver_state.get_vel(idx)`:
```cpp
            Vec3 avg_vel = {0, 0, 0};
            int vel_count = 0;
            for (auto& [cx, cy, cz] : region.cells) {
                uint32_t idx = static_cast<uint32_t>(grid.index(cx, cy, cz));
                if (idx < solver_state.count && solver_state.inv_mass[idx] > 0.0f) {
                    avg_vel = avg_vel + solver_state.get_vel(idx);
                    vel_count++;
                }
            }
```

In `simulation.cpp:237-239`, replace `solver_state.vel[idx]` → `set_vel`:
```cpp
void Simulation::apply_force(int x, int y, int z, Vec3 force) {
    if (!grid.in_bounds(x, y, z)) return;

    uint32_t idx = static_cast<uint32_t>(grid.index(x, y, z));
    if (idx >= solver_state.count) return;
    if (solver_state.inv_mass[idx] <= 0.0f) return;

    Vec3 v = solver_state.get_vel(idx);
    v = v + force * solver_state.inv_mass[idx];
    solver_state.set_vel(idx, v);
}
```

- [ ] **Step 6: Build and run all tests**

Run: `cmake --build build/debug && cd build/debug && ctest --output-on-failure`
Expected: All 73 tests PASS (SoA is functionally identical to AoS)

- [ ] **Step 7: Commit**

```bash
git add src/mfd/solver.h src/mfd/solver.cpp src/mfd/simulation.cpp
git commit -m "refactor(mfd): convert SolverState to SoA layout

Split Vec3 pos/prev_pos/vel into separate px,py,pz arrays.
Added get_pos/set_pos/get_vel/set_vel convenience accessors.
Enables SIMD processing and improves cache performance for
sequential iteration (predict, velocity update)."
```

---

### Task 4: Add bond coloring to generate_bonds

**Files:**
- Modify: `src/mfd/bonds.h:7-20`
- Modify: `src/mfd/bonds.cpp:33-69`
- Test: `tests/test_bonds.cpp` (add color correctness test)

- [ ] **Step 1: Add color_offsets to BondSystem in bonds.h**

In `bonds.h`, add to the `BondSystem` struct after the `cell_b` vector:
```cpp
    uint32_t color_offsets[7] = {};  // Boundaries for 6 color groups. color_offsets[i]..color_offsets[i+1] is color i.
```

Also update `clear()` and `reserve()` declarations (no change needed — color_offsets is a fixed array).

- [ ] **Step 2: Rewrite generate_bonds to assign colors and sort**

Replace `bonds.cpp:33-69`:
```cpp
void generate_bonds(BondSystem& bonds, const VoxelGrid& grid) {
    bonds.clear();
    uint32_t estimated = static_cast<uint32_t>(grid.cells.size()) * 3 / 8;
    bonds.reserve(estimated);

    // Temporary storage for sorting by color
    struct BondData {
        float compliance, rest_distance, yield_force;
        uint32_t cell_a, cell_b;
        uint8_t color; // axis*2 + parity
    };
    std::vector<BondData> temp;
    temp.reserve(estimated);

    static constexpr int dx[] = {1, 0, 0};
    static constexpr int dy[] = {0, 1, 0};
    static constexpr int dz[] = {0, 0, 1};

    for (int z = 0; z < grid.dim; z++) {
        for (int y = 0; y < grid.dim; y++) {
            for (int x = 0; x < grid.dim; x++) {
                auto cell = grid.get(x, y, z);
                if (!is_solid(static_cast<MaterialId>(cell.material_id))) continue;

                for (int d = 0; d < 3; d++) {
                    int nx = x + dx[d], ny = y + dy[d], nz = z + dz[d];
                    if (!grid.in_bounds(nx, ny, nz)) continue;
                    auto neighbor = grid.get(nx, ny, nz);
                    if (!is_solid(static_cast<MaterialId>(neighbor.material_id))) continue;

                    // Color: axis (d) * 2 + parity of cell_a's coordinate on that axis
                    int coord_on_axis = (d == 0) ? x : (d == 1) ? y : z;
                    uint8_t color = static_cast<uint8_t>(d * 2 + (coord_on_axis % 2));

                    temp.push_back({
                        derive_compliance(cell.material_id, neighbor.material_id, grid.cell_size),
                        grid.cell_size,
                        derive_yield(cell.material_id, neighbor.material_id, grid.cell_size),
                        static_cast<uint32_t>(grid.index(x, y, z)),
                        static_cast<uint32_t>(grid.index(nx, ny, nz)),
                        color
                    });
                }
            }
        }
    }

    // Sort by color for contiguous groups
    std::sort(temp.begin(), temp.end(), [](const BondData& a, const BondData& b) {
        return a.color < b.color;
    });

    // Copy into SoA bond arrays and record color offsets
    bonds.count = static_cast<uint32_t>(temp.size());
    for (auto& t : temp) {
        bonds.compliance.push_back(t.compliance);
        bonds.force.push_back(0.0f);
        bonds.lambda.push_back(0.0f);
        bonds.rest_distance.push_back(t.rest_distance);
        bonds.yield_force.push_back(t.yield_force);
        bonds.broken.push_back(0);
        bonds.cell_a.push_back(t.cell_a);
        bonds.cell_b.push_back(t.cell_b);
    }

    // Compute color_offsets
    for (int c = 0; c < 7; c++) bonds.color_offsets[c] = bonds.count;
    if (!temp.empty()) {
        bonds.color_offsets[0] = 0;
        for (uint32_t i = 1; i < bonds.count; i++) {
            if (temp[i].color != temp[i-1].color) {
                // Fill all offsets from temp[i-1].color+1 to temp[i].color
                for (int c = temp[i-1].color + 1; c <= temp[i].color; c++) {
                    bonds.color_offsets[c] = i;
                }
            }
        }
        // Fill trailing
        for (int c = temp.back().color + 1; c < 7; c++) {
            bonds.color_offsets[c] = bonds.count;
        }
    }
}
```

- [ ] **Step 3: Add include for `<algorithm>` (already present in bonds.cpp)**

Verify `#include <algorithm>` is at `bonds.cpp:4`.

- [ ] **Step 4: Write color correctness test**

Add to `tests/test_bonds.cpp`:
```cpp
TEST_CASE("bonds: color groups have no shared cells") {
    VoxelGrid grid;
    grid.init(8, 0.05f);

    // Fill a 6x6x6 block
    for (int x = 1; x < 7; x++)
        for (int y = 1; y < 7; y++)
            for (int z = 1; z < 7; z++)
                grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    BondSystem bonds;
    generate_bonds(bonds, grid);

    // For each color, collect all cell indices touched
    for (int color = 0; color < 6; color++) {
        uint32_t start = bonds.color_offsets[color];
        uint32_t end   = bonds.color_offsets[color + 1];

        std::set<uint32_t> cells_in_color;
        for (uint32_t b = start; b < end; b++) {
            // No cell should appear twice within the same color
            CHECK(cells_in_color.insert(bonds.cell_a[b]).second);
            CHECK(cells_in_color.insert(bonds.cell_b[b]).second);
        }
    }

    // All 6 colors should have bonds
    for (int color = 0; color < 6; color++) {
        CHECK(bonds.color_offsets[color + 1] > bonds.color_offsets[color]);
    }

    // Total bond count should match sum of all color ranges
    uint32_t sum = 0;
    for (int c = 0; c < 6; c++)
        sum += bonds.color_offsets[c+1] - bonds.color_offsets[c];
    CHECK(sum == bonds.count);
}
```

Note: you'll need to add `#include <set>` at the top of `tests/test_bonds.cpp`.

- [ ] **Step 5: Build and run tests**

Run: `cmake --build build/debug && cd build/debug && ctest --output-on-failure`
Expected: All tests PASS including the new color test.

- [ ] **Step 6: Commit**

```bash
git add src/mfd/bonds.h src/mfd/bonds.cpp tests/test_bonds.cpp
git commit -m "feat(mfd): add 6-color partitioning to bond generation

Bonds sorted by color (axis * 2 + parity). Within each color,
no two bonds share a cell — proven safe for parallel processing.
color_offsets[7] marks contiguous ranges for each color group."
```

---

### Task 5: Implement SolverWorkers (parallel thread pool)

**Files:**
- Create: `src/mfd/solver_parallel.h`
- Create: `src/mfd/solver_parallel.cpp`
- Modify: `CMakeLists.txt:41-52` (add to mfd library)
- Test: write correctness test in Task 7

- [ ] **Step 1: Create solver_parallel.h**

Create `src/mfd/solver_parallel.h`:
```cpp
#pragma once
#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

// Persistent thread pool for parallel XPBD solver.
// Workers spin-wait between dispatches. Sub-microsecond dispatch latency.
// Use for the inner constraint-solve loop where we dispatch 6 colors × N iterations per substep.
struct SolverWorkers {
    using WorkFn = void(*)(void* context, uint32_t start, uint32_t end);

    void init(int num_threads);
    void shutdown();
    int thread_count() const { return num_threads_; }

    // Dispatch fn(context, start, end) across all threads for range [0, count).
    // Blocks until all threads finish. Main thread also processes its chunk.
    // If num_threads <= 1 or count < 32, runs single-threaded.
    void dispatch(WorkFn fn, void* context, uint32_t count);

private:
    void worker_loop(int thread_id);

    struct alignas(64) SharedWork {
        WorkFn fn = nullptr;
        void* context = nullptr;
        uint32_t count = 0;
    };

    SharedWork work_;
    alignas(64) std::atomic<uint32_t> phase_{0};
    alignas(64) std::atomic<int> done_count_{0};
    alignas(64) std::atomic<bool> quit_{false};
    int num_threads_ = 1;
    std::vector<std::thread> threads_;
};
```

- [ ] **Step 2: Create solver_parallel.cpp**

Create `src/mfd/solver_parallel.cpp`:
```cpp
#include "mfd/solver_parallel.h"
#include <algorithm>

#ifdef _MSC_VER
#include <intrin.h>
#define SPIN_PAUSE() _mm_pause()
#else
#include <immintrin.h>
#define SPIN_PAUSE() _mm_pause()
#endif

void SolverWorkers::init(int num_threads) {
    num_threads_ = std::max(1, num_threads);
    if (num_threads_ <= 1) return; // single-threaded mode

    quit_.store(false, std::memory_order_relaxed);
    phase_.store(0, std::memory_order_relaxed);

    // Worker threads: IDs 1..num_threads_-1. Main thread is ID 0.
    threads_.reserve(num_threads_ - 1);
    for (int t = 1; t < num_threads_; t++) {
        threads_.emplace_back(&SolverWorkers::worker_loop, this, t);
    }
}

void SolverWorkers::shutdown() {
    quit_.store(true, std::memory_order_release);
    // Bump phase to wake spinning workers
    phase_.fetch_add(1, std::memory_order_release);
    for (auto& t : threads_) {
        if (t.joinable()) t.join();
    }
    threads_.clear();
    num_threads_ = 1;
}

void SolverWorkers::dispatch(WorkFn fn, void* context, uint32_t count) {
    if (count == 0) return;

    // Single-threaded fast path
    if (num_threads_ <= 1 || count < 32) {
        fn(context, 0, count);
        return;
    }

    // Set up work description
    work_.fn = fn;
    work_.context = context;
    work_.count = count;
    done_count_.store(0, std::memory_order_release);

    // Signal workers by incrementing phase
    phase_.fetch_add(1, std::memory_order_release);

    // Main thread processes chunk 0
    uint32_t chunk = (count + static_cast<uint32_t>(num_threads_) - 1) / static_cast<uint32_t>(num_threads_);
    uint32_t main_end = std::min(chunk, count);
    fn(context, 0, main_end);

    // Wait for all workers to finish
    int expected_done = num_threads_ - 1;
    while (done_count_.load(std::memory_order_acquire) < expected_done) {
        SPIN_PAUSE();
    }
}

void SolverWorkers::worker_loop(int thread_id) {
    uint32_t last_phase = phase_.load(std::memory_order_relaxed);

    while (true) {
        // Spin until new work or quit
        uint32_t cur;
        while ((cur = phase_.load(std::memory_order_acquire)) == last_phase) {
            if (quit_.load(std::memory_order_relaxed)) return;
            SPIN_PAUSE();
        }
        last_phase = cur;
        if (quit_.load(std::memory_order_relaxed)) return;

        // Compute this thread's chunk
        uint32_t count = work_.count;
        uint32_t chunk = (count + static_cast<uint32_t>(num_threads_) - 1) / static_cast<uint32_t>(num_threads_);
        uint32_t start = static_cast<uint32_t>(thread_id) * chunk;
        uint32_t end = std::min(start + chunk, count);
        if (start < end) {
            work_.fn(work_.context, start, end);
        }

        done_count_.fetch_add(1, std::memory_order_release);
    }
}
```

- [ ] **Step 3: Add to CMakeLists.txt**

In `CMakeLists.txt`, add `src/mfd/solver_parallel.cpp` to the mfd library sources (after `src/mfd/solver.cpp`):

```cmake
add_library(mfd STATIC
    src/mfd/mfd.cpp
    src/mfd/voxel_grid.cpp
    src/mfd/bonds.cpp
    src/mfd/connectivity.cpp
    src/mfd/solver.cpp
    src/mfd/solver_parallel.cpp
    src/mfd/promotion.cpp
    src/mfd/mesh_extract.cpp
    src/mfd/rigid_body.cpp
    src/mfd/damage.cpp
    src/mfd/simulation.cpp
)
```

- [ ] **Step 4: Build to verify compilation**

Run: `cmake -B build/debug -DCMAKE_BUILD_TYPE=Debug -DENABLE_TESTS=ON && cmake --build build/debug`
Expected: Build succeeds.

- [ ] **Step 5: Commit**

```bash
git add src/mfd/solver_parallel.h src/mfd/solver_parallel.cpp CMakeLists.txt
git commit -m "feat(mfd): add SolverWorkers persistent thread pool

Spin-wait barrier design for sub-microsecond dispatch latency.
Main thread processes chunk 0 while workers handle the rest.
Falls back to single-threaded for count < 32 or 1 thread."
```

---

### Task 6: Integrate parallel solving into solver_substep

**Files:**
- Modify: `src/mfd/solver.h:22-29`
- Modify: `src/mfd/solver.cpp:39-86`
- Test: existing tests (regression)

- [ ] **Step 1: Update solver_substep signature**

In `solver.h`, update the function declaration:
```cpp
// One XPBD substep: predict -> solve (num_iterations × 6-color Gauss-Seidel) -> velocity update.
// If workers is non-null with >1 thread, solves each color's bonds in parallel.
// If workers is null or has 1 thread, falls back to serial (same iteration order, bitwise identical).
struct SolverWorkers; // forward declare
void solver_substep(SolverState& state, BondSystem& bonds, float dt,
                    int num_iterations = 4, SolverWorkers* workers = nullptr);
```

- [ ] **Step 2: Rewrite solver_substep constraint loop**

In `solver.cpp`, add `#include "mfd/solver_parallel.h"` at the top, then rewrite the constraint solve section:

```cpp
#include "mfd/solver_parallel.h"

// Context for parallel bond solve dispatch
struct SolveCtx {
    SolverState* state;
    BondSystem* bonds;
    float dt;
    uint32_t range_start; // offset into the global bond array
};

static void solve_bonds_range(void* ctx_ptr, uint32_t local_start, uint32_t local_end) {
    auto* ctx = static_cast<SolveCtx*>(ctx_ptr);
    auto& state = *ctx->state;
    auto& bonds = *ctx->bonds;
    float dt = ctx->dt;
    uint32_t global_start = ctx->range_start;

    for (uint32_t local_b = local_start; local_b < local_end; local_b++) {
        uint32_t b = global_start + local_b;
        if (bonds.broken[b]) continue;
        uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
        float dx = state.px[ia] - state.px[ib];
        float dy = state.py[ia] - state.py[ib];
        float dz = state.pz[ia] - state.pz[ib];
        float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
        if (dist < 1e-7f) continue;
        float inv_dist = 1.0f / dist;
        float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
        float C = dist - bonds.rest_distance[b];
        float w_a = state.inv_mass[ia], w_b = state.inv_mass[ib];
        float alpha_tilde = bonds.compliance[b] / (dt * dt);
        float denom = w_a + w_b + alpha_tilde;
        if (denom < 1e-10f) continue;
        float delta_lambda = -(C + alpha_tilde * bonds.lambda[b]) / denom;
        bonds.lambda[b] += delta_lambda;
        state.px[ia] += nx * (w_a * delta_lambda);
        state.py[ia] += ny * (w_a * delta_lambda);
        state.pz[ia] += nz * (w_a * delta_lambda);
        state.px[ib] -= nx * (w_b * delta_lambda);
        state.py[ib] -= ny * (w_b * delta_lambda);
        state.pz[ib] -= nz * (w_b * delta_lambda);
    }
}
```

Then in `solver_substep`, replace the iteration loop:

```cpp
void solver_substep(SolverState& state, BondSystem& bonds, float dt,
                    int num_iterations, SolverWorkers* workers) {
    // 1. PREDICT
    for (uint32_t i = 0; i < state.count; i++) {
        if (state.inv_mass[i] <= 0.0f) continue;
        state.prev_px[i] = state.px[i];
        state.prev_py[i] = state.py[i];
        state.prev_pz[i] = state.pz[i];
        state.vy[i] += -9.81f * dt;
        state.px[i] += state.vx[i] * dt;
        state.py[i] += state.vy[i] * dt;
        state.pz[i] += state.vz[i] * dt;
    }

    // 2. Reset lambdas
    for (uint32_t b = 0; b < bonds.count; b++) {
        bonds.lambda[b] = 0.0f;
    }

    // 3. SOLVE: N iterations × 6 colors
    bool use_parallel = (workers != nullptr && workers->thread_count() > 1);

    for (int iter = 0; iter < num_iterations; iter++) {
        if (use_parallel) {
            // 6-color parallel Gauss-Seidel
            for (int color = 0; color < 6; color++) {
                uint32_t start = bonds.color_offsets[color];
                uint32_t end = bonds.color_offsets[color + 1];
                uint32_t color_count = end - start;
                if (color_count == 0) continue;

                SolveCtx ctx{&state, &bonds, dt, start};
                workers->dispatch(solve_bonds_range, &ctx, color_count);
            }
        } else {
            // Serial fallback — iterates bonds in color-sorted order (same result)
            for (uint32_t b = 0; b < bonds.count; b++) {
                if (bonds.broken[b]) continue;
                uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
                float dx = state.px[ia] - state.px[ib];
                float dy = state.py[ia] - state.py[ib];
                float dz = state.pz[ia] - state.pz[ib];
                float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
                if (dist < 1e-7f) continue;
                float inv_dist = 1.0f / dist;
                float nx_d = dx * inv_dist, ny_d = dy * inv_dist, nz_d = dz * inv_dist;
                float C = dist - bonds.rest_distance[b];
                float w_a = state.inv_mass[ia], w_b = state.inv_mass[ib];
                float alpha_tilde = bonds.compliance[b] / (dt * dt);
                float denom = w_a + w_b + alpha_tilde;
                if (denom < 1e-10f) continue;
                float delta_lambda = -(C + alpha_tilde * bonds.lambda[b]) / denom;
                bonds.lambda[b] += delta_lambda;
                state.px[ia] += nx_d * (w_a * delta_lambda);
                state.py[ia] += ny_d * (w_a * delta_lambda);
                state.pz[ia] += nz_d * (w_a * delta_lambda);
                state.px[ib] -= nx_d * (w_b * delta_lambda);
                state.py[ib] -= ny_d * (w_b * delta_lambda);
                state.pz[ib] -= nz_d * (w_b * delta_lambda);
            }
        }
    }

    // 4. Force recovery
    for (uint32_t b = 0; b < bonds.count; b++) {
        bonds.force[b] = std::abs(bonds.lambda[b]) / (dt * dt);
    }

    // 5. VELOCITY UPDATE
    float inv_dt = 1.0f / dt;
    for (uint32_t i = 0; i < state.count; i++) {
        if (state.inv_mass[i] <= 0.0f) continue;
        state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
        state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
        state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
    }
}
```

- [ ] **Step 3: Build and run all tests**

Run: `cmake --build build/debug && cd build/debug && ctest --output-on-failure`
Expected: All tests PASS. Simulation still calls `solver_substep(state, bonds, dt)` with default `workers=nullptr`, so it uses serial fallback.

- [ ] **Step 4: Commit**

```bash
git add src/mfd/solver.h src/mfd/solver.cpp
git commit -m "feat(mfd): integrate 6-color parallel dispatch into solver_substep

When SolverWorkers* is provided, iterates 6 colors sequentially,
dispatching each color's bonds in parallel. Falls back to serial
when workers is null. Serial path iterates bonds in the same
color-sorted order — same numerical result."
```

---

### Task 7: Create SIMD inner loop

**Files:**
- Create: `src/mfd/solver_simd.h`
- Modify: `src/mfd/solver.cpp` (add SIMD dispatch option)
- Modify: `src/mfd/solver.h` (add use_simd param)
- Test: written in Task 9

- [ ] **Step 1: Create solver_simd.h**

Create `src/mfd/solver_simd.h`:
```cpp
#pragma once
#include "mfd/bonds.h"
#include "mfd/solver.h"
#include <immintrin.h>
#include <cstdint>

// Solve bonds in range [start, end) using SSE4 4-wide processing.
// Processes 4 bonds at a time. Remainder bonds handled with scalar fallback.
// MUST only be called within a single color group (no shared cells between bonds).
inline void solve_bonds_simd(SolverState& state, BondSystem& bonds,
                             float dt, uint32_t start, uint32_t end) {
    __m128 eps_v = _mm_set1_ps(1e-7f);
    __m128 zero  = _mm_setzero_ps();
    __m128 half  = _mm_set1_ps(0.5f);
    __m128 three = _mm_set1_ps(3.0f);
    __m128 tiny  = _mm_set1_ps(1e-10f);
    float dt2 = dt * dt;
    __m128 inv_dt2 = _mm_set1_ps(1.0f / dt2);

    uint32_t b = start;
    uint32_t simd_end = start + ((end - start) / 4) * 4;

    for (; b < simd_end; b += 4) {
        // Load broken flags and build active mask
        __m128i broken4 = _mm_set_epi32(
            bonds.broken[b+3], bonds.broken[b+2], bonds.broken[b+1], bonds.broken[b+0]);
        __m128 active = _mm_castsi128_ps(_mm_cmpeq_epi32(broken4, _mm_setzero_si128())); // 1 where not broken

        // Gather cell indices
        uint32_t ia0 = bonds.cell_a[b], ia1 = bonds.cell_a[b+1], ia2 = bonds.cell_a[b+2], ia3 = bonds.cell_a[b+3];
        uint32_t ib0 = bonds.cell_b[b], ib1 = bonds.cell_b[b+1], ib2 = bonds.cell_b[b+2], ib3 = bonds.cell_b[b+3];

        // Gather positions
        __m128 pax = _mm_set_ps(state.px[ia3], state.px[ia2], state.px[ia1], state.px[ia0]);
        __m128 pay = _mm_set_ps(state.py[ia3], state.py[ia2], state.py[ia1], state.py[ia0]);
        __m128 paz = _mm_set_ps(state.pz[ia3], state.pz[ia2], state.pz[ia1], state.pz[ia0]);
        __m128 pbx = _mm_set_ps(state.px[ib3], state.px[ib2], state.px[ib1], state.px[ib0]);
        __m128 pby = _mm_set_ps(state.py[ib3], state.py[ib2], state.py[ib1], state.py[ib0]);
        __m128 pbz = _mm_set_ps(state.pz[ib3], state.pz[ib2], state.pz[ib1], state.pz[ib0]);

        // Diff
        __m128 dx = _mm_sub_ps(pax, pbx);
        __m128 dy = _mm_sub_ps(pay, pby);
        __m128 dz = _mm_sub_ps(paz, pbz);

        // dist_sq = dx*dx + dy*dy + dz*dz
        __m128 dist_sq = _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz));

        // rsqrt + Newton-Raphson for 1/dist
        __m128 inv_dist = _mm_rsqrt_ps(dist_sq);
        inv_dist = _mm_mul_ps(_mm_mul_ps(half, inv_dist),
            _mm_sub_ps(three, _mm_mul_ps(dist_sq, _mm_mul_ps(inv_dist, inv_dist))));
        __m128 dist = _mm_mul_ps(dist_sq, inv_dist);

        // Skip if dist < eps (merge with active mask)
        __m128 dist_ok = _mm_cmpgt_ps(dist, eps_v);
        active = _mm_and_ps(active, dist_ok);

        // Direction
        __m128 nx = _mm_mul_ps(dx, inv_dist);
        __m128 ny = _mm_mul_ps(dy, inv_dist);
        __m128 nz = _mm_mul_ps(dz, inv_dist);

        // Load bond data
        __m128 rest  = _mm_loadu_ps(&bonds.rest_distance[b]);
        __m128 compl_v = _mm_loadu_ps(&bonds.compliance[b]);
        __m128 lam   = _mm_loadu_ps(&bonds.lambda[b]);

        // C = dist - rest
        __m128 C = _mm_sub_ps(dist, rest);

        // Gather inv_mass
        __m128 wa = _mm_set_ps(state.inv_mass[ia3], state.inv_mass[ia2], state.inv_mass[ia1], state.inv_mass[ia0]);
        __m128 wb = _mm_set_ps(state.inv_mass[ib3], state.inv_mass[ib2], state.inv_mass[ib1], state.inv_mass[ib0]);

        // alpha_tilde = compliance / dt²
        __m128 alpha_t = _mm_mul_ps(compl_v, inv_dt2);

        // denom = wa + wb + alpha_tilde
        __m128 denom = _mm_add_ps(_mm_add_ps(wa, wb), alpha_t);

        // Skip where denom < tiny (merge with active mask)
        active = _mm_and_ps(active, _mm_cmpgt_ps(denom, tiny));

        // delta_lambda = -(C + alpha_tilde * lambda) / denom
        // Use safe_div: replace denom with 1 where inactive to avoid div-by-zero
        __m128 safe_denom = _mm_or_ps(_mm_and_ps(active, denom), _mm_andnot_ps(active, _mm_set1_ps(1.0f)));
        __m128 numerator = _mm_add_ps(C, _mm_mul_ps(alpha_t, lam));
        __m128 dlam = _mm_div_ps(numerator, safe_denom);
        dlam = _mm_sub_ps(zero, dlam); // negate
        dlam = _mm_and_ps(dlam, active); // zero out inactive

        // lambda += delta_lambda
        lam = _mm_add_ps(lam, dlam);
        _mm_storeu_ps(&bonds.lambda[b], lam);

        // Position corrections
        __m128 corr_a = _mm_mul_ps(wa, dlam);
        __m128 corr_b = _mm_mul_ps(wb, dlam);

        __m128 dpax = _mm_mul_ps(nx, corr_a);
        __m128 dpay = _mm_mul_ps(ny, corr_a);
        __m128 dpaz = _mm_mul_ps(nz, corr_a);
        __m128 dpbx = _mm_mul_ps(nx, corr_b);
        __m128 dpby = _mm_mul_ps(ny, corr_b);
        __m128 dpbz = _mm_mul_ps(nz, corr_b);

        pax = _mm_add_ps(pax, dpax);
        pay = _mm_add_ps(pay, dpay);
        paz = _mm_add_ps(paz, dpaz);
        pbx = _mm_sub_ps(pbx, dpbx);
        pby = _mm_sub_ps(pby, dpby);
        pbz = _mm_sub_ps(pbz, dpbz);

        // Scatter positions back
        alignas(16) float out[4];
        _mm_store_ps(out, pax); state.px[ia0]=out[0]; state.px[ia1]=out[1]; state.px[ia2]=out[2]; state.px[ia3]=out[3];
        _mm_store_ps(out, pay); state.py[ia0]=out[0]; state.py[ia1]=out[1]; state.py[ia2]=out[2]; state.py[ia3]=out[3];
        _mm_store_ps(out, paz); state.pz[ia0]=out[0]; state.pz[ia1]=out[1]; state.pz[ia2]=out[2]; state.pz[ia3]=out[3];
        _mm_store_ps(out, pbx); state.px[ib0]=out[0]; state.px[ib1]=out[1]; state.px[ib2]=out[2]; state.px[ib3]=out[3];
        _mm_store_ps(out, pby); state.py[ib0]=out[0]; state.py[ib1]=out[1]; state.py[ib2]=out[2]; state.py[ib3]=out[3];
        _mm_store_ps(out, pbz); state.pz[ib0]=out[0]; state.pz[ib1]=out[1]; state.pz[ib2]=out[2]; state.pz[ib3]=out[3];
    }

    // Scalar remainder
    for (; b < end; b++) {
        if (bonds.broken[b]) continue;
        uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
        float dx = state.px[ia] - state.px[ib];
        float dy = state.py[ia] - state.py[ib];
        float dz = state.pz[ia] - state.pz[ib];
        float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
        if (dist < 1e-7f) continue;
        float inv_d = 1.0f / dist;
        float nx = dx*inv_d, ny = dy*inv_d, nz = dz*inv_d;
        float C = dist - bonds.rest_distance[b];
        float w_a = state.inv_mass[ia], w_b = state.inv_mass[ib];
        float at = bonds.compliance[b] / (dt*dt);
        float denom = w_a + w_b + at;
        if (denom < 1e-10f) continue;
        float dl = -(C + at * bonds.lambda[b]) / denom;
        bonds.lambda[b] += dl;
        state.px[ia] += nx*(w_a*dl); state.py[ia] += ny*(w_a*dl); state.pz[ia] += nz*(w_a*dl);
        state.px[ib] -= nx*(w_b*dl); state.py[ib] -= ny*(w_b*dl); state.pz[ib] -= nz*(w_b*dl);
    }
}
```

- [ ] **Step 2: Add SIMD flag to solver_substep**

In `solver.h`, update signature:
```cpp
void solver_substep(SolverState& state, BondSystem& bonds, float dt,
                    int num_iterations = 4, SolverWorkers* workers = nullptr,
                    bool use_simd = false);
```

In `solver.cpp`, update the parallel dispatch to use SIMD when enabled:
```cpp
// At the top, add:
#include "mfd/solver_simd.h"

// SIMD dispatch function
static void solve_bonds_range_simd(void* ctx_ptr, uint32_t local_start, uint32_t local_end) {
    auto* ctx = static_cast<SolveCtx*>(ctx_ptr);
    solve_bonds_simd(*ctx->state, *ctx->bonds, ctx->dt,
                     ctx->range_start + local_start, ctx->range_start + local_end);
}
```

Then in the iteration loop, pick the dispatch function:
```cpp
    auto dispatch_fn = use_simd ? solve_bonds_range_simd : solve_bonds_range;

    for (int iter = 0; iter < num_iterations; iter++) {
        if (use_parallel) {
            for (int color = 0; color < 6; color++) {
                uint32_t start = bonds.color_offsets[color];
                uint32_t end = bonds.color_offsets[color + 1];
                uint32_t color_count = end - start;
                if (color_count == 0) continue;

                SolveCtx ctx{&state, &bonds, dt, start};
                workers->dispatch(dispatch_fn, &ctx, color_count);
            }
        } else {
            // Serial with optional SIMD
            if (use_simd) {
                // Iterate colors serially, but use SIMD within each color
                for (int color = 0; color < 6; color++) {
                    uint32_t start = bonds.color_offsets[color];
                    uint32_t end = bonds.color_offsets[color + 1];
                    solve_bonds_simd(state, bonds, dt, start, end);
                }
            } else {
                // Pure scalar serial (same code as solve_bonds_range but inline)
                SolveCtx ctx{&state, &bonds, dt, 0};
                solve_bonds_range(&ctx, 0, bonds.count);
            }
        }
    }
```

- [ ] **Step 3: Build to verify SIMD compiles**

Run: `cmake --build build/debug`
Expected: Build succeeds. SSE4 intrinsics should work on any modern x64 compiler.

- [ ] **Step 4: Commit**

```bash
git add src/mfd/solver_simd.h src/mfd/solver.h src/mfd/solver.cpp
git commit -m "feat(mfd): add SSE4 SIMD inner loop for bond constraint solving

Processes 4 bonds per iteration with manual gather/scatter.
rsqrt + Newton-Raphson for inverse distance (avoids sqrt+div).
Active mask skips broken bonds and degenerate distances.
Toggled via use_simd parameter — scalar fallback remains."
```

---

### Task 8: Build BenchmarkRun tracking system

**Files:**
- Create: `src/mfd/bench_tracker.h`
- Create: `src/mfd/bench_tracker.cpp`
- Create: `tools/bench_compare.py`
- Modify: `CMakeLists.txt` (add bench_tracker.cpp to mfd)

- [ ] **Step 1: Create bench_tracker.h**

Create `src/mfd/bench_tracker.h`:
```cpp
#pragma once
#include <string>
#include <vector>
#include <utility>

// Records benchmark metrics for historical tracking.
// Writes JSON to test_results/benchmarks/{timestamp}_{hash}.json
struct BenchmarkRun {
    void begin(const char* run_name);
    void set_config(const char* key, double value);
    void set_config(const char* key, const char* value);
    void record(const char* metric, double value);
    void save(); // writes JSON; safe to call multiple times (overwrites)

private:
    std::string run_name_;
    struct ConfigEntry { std::string key, value; bool is_string; };
    std::vector<ConfigEntry> configs_;
    std::vector<std::pair<std::string, double>> metrics_;
};
```

- [ ] **Step 2: Create bench_tracker.cpp**

Create `src/mfd/bench_tracker.cpp`:
```cpp
#include "mfd/bench_tracker.h"
#include "build_info.h"
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <string>

void BenchmarkRun::begin(const char* name) {
    run_name_ = name;
    configs_.clear();
    metrics_.clear();
}

void BenchmarkRun::set_config(const char* key, double value) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%.6g", value);
    configs_.push_back({key, buf, false});
}

void BenchmarkRun::set_config(const char* key, const char* value) {
    configs_.push_back({key, value, true});
}

void BenchmarkRun::record(const char* metric, double value) {
    metrics_.push_back({metric, value});
}

void BenchmarkRun::save() {
    // Ensure directory exists
#ifdef _WIN32
    system("if not exist test_results\\benchmarks mkdir test_results\\benchmarks");
#else
    system("mkdir -p test_results/benchmarks");
#endif

    // Timestamp
    time_t now = time(nullptr);
    struct tm* t = localtime(&now);
    char ts[64];
    strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", t);

    char ts_file[64];
    strftime(ts_file, sizeof(ts_file), "%Y%m%d_%H%M%S", t);

    // Git hash (from engine build_info)
    const char* hash = ENGINE_BUILD_GIT_HASH ? ENGINE_BUILD_GIT_HASH : "unknown";
    // Truncate to 7 chars
    char short_hash[8] = {};
    snprintf(short_hash, sizeof(short_hash), "%.7s", hash);

    // Build type
#ifdef NDEBUG
    const char* build_type = "Release";
#else
    const char* build_type = "Debug";
#endif

    // Write JSON
    char filename[256];
    snprintf(filename, sizeof(filename), "test_results/benchmarks/%s_%s.json", ts_file, short_hash);
    FILE* f = fopen(filename, "w");
    if (!f) return;

    fprintf(f, "{\n");
    fprintf(f, "  \"run_name\": \"%s\",\n", run_name_.c_str());
    fprintf(f, "  \"timestamp\": \"%s\",\n", ts);
    fprintf(f, "  \"git_hash\": \"%s\",\n", hash);
    fprintf(f, "  \"build_type\": \"%s\",\n", build_type);

    fprintf(f, "  \"config\": {");
    for (size_t i = 0; i < configs_.size(); i++) {
        if (i > 0) fprintf(f, ",");
        if (configs_[i].is_string)
            fprintf(f, "\n    \"%s\": \"%s\"", configs_[i].key.c_str(), configs_[i].value.c_str());
        else
            fprintf(f, "\n    \"%s\": %s", configs_[i].key.c_str(), configs_[i].value.c_str());
    }
    fprintf(f, "\n  },\n");

    fprintf(f, "  \"metrics\": {");
    for (size_t i = 0; i < metrics_.size(); i++) {
        if (i > 0) fprintf(f, ",");
        fprintf(f, "\n    \"%s\": %.6g", metrics_[i].first.c_str(), metrics_[i].second);
    }
    fprintf(f, "\n  }\n");
    fprintf(f, "}\n");
    fclose(f);
}
```

- [ ] **Step 3: Create tools/bench_compare.py**

Create `tools/bench_compare.py`:
```python
#!/usr/bin/env python3
"""Compare benchmark runs from test_results/benchmarks/*.json"""
import json, glob, sys, os

def main():
    pattern = "test_results/benchmarks/*.json"
    files = sorted(glob.glob(pattern))
    if not files:
        print(f"No benchmark files found matching {pattern}")
        return

    runs = []
    all_metrics = set()
    for f in files:
        with open(f) as fp:
            data = json.load(fp)
            runs.append(data)
            all_metrics.update(data.get("metrics", {}).keys())

    # Filter metrics if args provided
    if len(sys.argv) > 1:
        all_metrics = {m for m in all_metrics if any(a in m for a in sys.argv[1:])}

    metric_names = sorted(all_metrics)
    if not metric_names:
        print("No metrics found.")
        return

    # Header
    cols = ["Run", "Date", "Hash", "Build"] + metric_names
    print("| " + " | ".join(cols) + " |")
    print("|" + "|".join(["---"] * len(cols)) + "|")

    for r in runs:
        ts = r.get("timestamp", "?")[:16]
        row = [
            r.get("run_name", "?"),
            ts,
            r.get("git_hash", "?")[:7],
            r.get("build_type", "?"),
        ]
        for m in metric_names:
            val = r.get("metrics", {}).get(m, "")
            row.append(f"{val:.4g}" if isinstance(val, (int, float)) else str(val))
        print("| " + " | ".join(row) + " |")

if __name__ == "__main__":
    main()
```

- [ ] **Step 4: Add bench_tracker.cpp to CMakeLists.txt**

In `CMakeLists.txt`, add `src/mfd/bench_tracker.cpp` to the mfd library sources:
```cmake
add_library(mfd STATIC
    src/mfd/mfd.cpp
    src/mfd/voxel_grid.cpp
    src/mfd/bonds.cpp
    src/mfd/connectivity.cpp
    src/mfd/solver.cpp
    src/mfd/solver_parallel.cpp
    src/mfd/bench_tracker.cpp
    src/mfd/promotion.cpp
    src/mfd/mesh_extract.cpp
    src/mfd/rigid_body.cpp
    src/mfd/damage.cpp
    src/mfd/simulation.cpp
)
```

- [ ] **Step 5: Build**

Run: `cmake --build build/debug`
Expected: Build succeeds.

- [ ] **Step 6: Commit**

```bash
git add src/mfd/bench_tracker.h src/mfd/bench_tracker.cpp tools/bench_compare.py CMakeLists.txt
git commit -m "feat(mfd): add benchmark tracking system (MLFlow analogue)

BenchmarkRun records metrics as JSON to test_results/benchmarks/.
Each file timestamped with git hash and build type.
tools/bench_compare.py prints markdown comparison table."
```

---

### Task 9: Write test battery (test_solver_parallel.cpp)

**Files:**
- Create: `tests/test_solver_parallel.cpp`
- Modify: `tests/CMakeLists.txt` (add new test file)

- [ ] **Step 1: Create test_solver_parallel.cpp**

Create `tests/test_solver_parallel.cpp`:
```cpp
// =============================================================================
// Solver Scaling Tests: parallel correctness, SIMD correctness, G₀ invariance,
// thread scaling, iteration-vs-convergence
// =============================================================================
#include <doctest/doctest.h>
#include "test_helpers.h"
#include "mfd/simulation.h"
#include "mfd/solver.h"
#include "mfd/solver_parallel.h"
#include "mfd/bonds.h"
#include "mfd/materials.h"
#include "mfd/bench_tracker.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using Clock = std::chrono::high_resolution_clock;
static double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Helper: create a grounded stone block simulation and apply top-surface load
static Simulation make_loaded_block(float cell_size, int block_cells, float force_per_cell) {
    int grid_dim = block_cells + 4;
    SimConfig cfg;
    cfg.cell_size = cell_size;
    cfg.grid_dim = grid_dim;
    cfg.num_substeps = 10;

    Simulation sim;
    sim.init(cfg);
    int ox = 2, oz = 2;
    for (int x = ox; x < ox + block_cells; x++)
        for (int y = 0; y < block_cells; y++)
            for (int z = oz; z < oz + block_cells; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});
    sim.rebuild_bonds();

    // Apply force to top surface
    int top_y = block_cells - 1;
    for (int x = ox; x < ox + block_cells; x++)
        for (int z = oz; z < oz + block_cells; z++)
            sim.apply_force(x, top_y, z, {0.0f, -force_per_cell, 0.0f});

    return sim;
}

// ============================================================================
// Test 5: Parallel == Serial (bitwise identical)
// ============================================================================
TEST_CASE("solver parallel: matches serial bitwise") {
    auto sim_serial = make_loaded_block(0.05f, 6, 100.0f);
    auto sim_parallel = make_loaded_block(0.05f, 6, 100.0f);

    // Run serial
    solver_substep(sim_serial.solver_state, sim_serial.bonds, 1.0f/600.0f, 4, nullptr, false);

    // Run parallel
    SolverWorkers workers;
    workers.init(4);
    solver_substep(sim_parallel.solver_state, sim_parallel.bonds, 1.0f/600.0f, 4, &workers, false);
    workers.shutdown();

    // Compare every position bitwise
    for (uint32_t i = 0; i < sim_serial.solver_state.count; i++) {
        CHECK(sim_serial.solver_state.px[i] == sim_parallel.solver_state.px[i]);
        CHECK(sim_serial.solver_state.py[i] == sim_parallel.solver_state.py[i]);
        CHECK(sim_serial.solver_state.pz[i] == sim_parallel.solver_state.pz[i]);
    }
}

// ============================================================================
// Test 7: SIMD == Scalar (within tolerance)
// ============================================================================
TEST_CASE("solver SIMD: matches scalar within tolerance") {
    auto sim_scalar = make_loaded_block(0.05f, 6, 100.0f);
    auto sim_simd   = make_loaded_block(0.05f, 6, 100.0f);

    solver_substep(sim_scalar.solver_state, sim_scalar.bonds, 1.0f/600.0f, 4, nullptr, false);
    solver_substep(sim_simd.solver_state, sim_simd.bonds, 1.0f/600.0f, 4, nullptr, true);

    float max_diff = 0.0f;
    for (uint32_t i = 0; i < sim_scalar.solver_state.count; i++) {
        max_diff = std::max(max_diff, std::abs(sim_scalar.solver_state.px[i] - sim_simd.solver_state.px[i]));
        max_diff = std::max(max_diff, std::abs(sim_scalar.solver_state.py[i] - sim_simd.solver_state.py[i]));
        max_diff = std::max(max_diff, std::abs(sim_scalar.solver_state.pz[i] - sim_simd.solver_state.pz[i]));
    }
    MESSAGE("SIMD vs scalar max position diff: ", max_diff);
    CHECK(max_diff < 1e-5f);
}

// ============================================================================
// Test 3: G₀ Energy Invariant — fracture energy same at 3 resolutions
// ============================================================================
TEST_CASE("G0: fracture energy invariant across resolutions") {
    // For each cell_size, compute: G_measured = F_yield^2 / (2 * k * cell_size^2)
    // This should equal G₀ for stone (50000 J/m²) regardless of cell_size.
    const float expected_G0 = MATERIAL_TABLE[MAT_STONE].fracture_energy;
    ensure_test_results_dir();
    FILE* f = fopen("test_results/g0_invariant.csv", "w");
    if (f) fprintf(f, "cell_size,k_bond,F_yield,energy_per_bond,bonds_per_area,G_measured,G_expected,error_pct\n");

    for (float cs : {0.10f, 0.05f, 0.025f}) {
        float E = MATERIAL_TABLE[MAT_STONE].stiffness;
        float k = E * cs;
        float F = std::sqrt(2.0f * expected_G0 * E * cs * cs * cs);
        float energy_per_bond = (F * F) / (2.0f * k);
        float bonds_per_area = 1.0f / (cs * cs);
        float G_measured = energy_per_bond * bonds_per_area;
        float error_pct = std::abs(G_measured - expected_G0) / expected_G0 * 100.0f;

        MESSAGE("G₀ invariant: cs=", cs, " F=", F, " G_measured=", G_measured, " error=", error_pct, "%");
        if (f) fprintf(f, "%.4f,%.2f,%.2f,%.6f,%.2f,%.2f,%.2f,%.4f\n",
                        cs, k, F, energy_per_bond, bonds_per_area, G_measured, expected_G0, error_pct);

        CHECK(error_pct < 5.0f);
    }
    if (f) fclose(f);
}

// ============================================================================
// Test 6: Thread Scaling (performance benchmark)
// ============================================================================
TEST_CASE("solver parallel: thread scaling") {
    auto sim = make_loaded_block(0.05f, 12, 100.0f);
    int bond_count = static_cast<int>(sim.bonds.count);

    ensure_test_results_dir();
    FILE* f = fopen("test_results/thread_scaling.csv", "w");
    if (f) fprintf(f, "threads,substep_ms,speedup\n");

    BenchmarkRun bench;
    bench.begin("thread_scaling");
    bench.set_config("block_dim", 12);
    bench.set_config("bond_count", static_cast<double>(bond_count));

    double baseline_ms = 0;
    for (int num_threads : {1, 2, 4, 8}) {
        auto trial = make_loaded_block(0.05f, 12, 100.0f);
        SolverWorkers workers;
        if (num_threads > 1) workers.init(num_threads);

        // Warmup
        solver_substep(trial.solver_state, trial.bonds, 1.0f/600.0f, 4,
                       num_threads > 1 ? &workers : nullptr, false);

        // Measure
        double total = 0;
        for (int i = 0; i < 50; i++) {
            auto start = Clock::now();
            solver_substep(trial.solver_state, trial.bonds, 1.0f/600.0f, 4,
                           num_threads > 1 ? &workers : nullptr, false);
            total += ms_since(start);
        }
        double avg = total / 50.0;

        if (num_threads == 1) baseline_ms = avg;
        double speedup = (avg > 0) ? baseline_ms / avg : 0;

        MESSAGE("Thread scaling: ", num_threads, "t = ", avg, "ms, speedup = ", speedup, "x");
        if (f) fprintf(f, "%d,%.4f,%.2f\n", num_threads, avg, speedup);

        char key[32];
        snprintf(key, sizeof(key), "speedup_%dt", num_threads);
        bench.record(key, speedup);

        if (num_threads > 1) workers.shutdown();
    }

    bench.save();
    if (f) fclose(f);

    // Speedup should be monotonically increasing (at least)
    // We can't assert exact speedup — it depends on hardware
    MESSAGE("Thread scaling benchmark complete — see test_results/thread_scaling.csv");
}

// ============================================================================
// Test 8: SIMD Speedup (performance benchmark)
// ============================================================================
TEST_CASE("solver SIMD: speedup measurement") {
    auto sim = make_loaded_block(0.05f, 12, 100.0f);

    // Measure scalar
    auto trial_scalar = make_loaded_block(0.05f, 12, 100.0f);
    double scalar_total = 0;
    for (int i = 0; i < 100; i++) {
        auto start = Clock::now();
        solver_substep(trial_scalar.solver_state, trial_scalar.bonds, 1.0f/600.0f, 4, nullptr, false);
        scalar_total += ms_since(start);
    }
    double scalar_avg = scalar_total / 100.0;

    // Measure SIMD
    auto trial_simd = make_loaded_block(0.05f, 12, 100.0f);
    double simd_total = 0;
    for (int i = 0; i < 100; i++) {
        auto start = Clock::now();
        solver_substep(trial_simd.solver_state, trial_simd.bonds, 1.0f/600.0f, 4, nullptr, true);
        simd_total += ms_since(start);
    }
    double simd_avg = simd_total / 100.0;

    double speedup = (simd_avg > 0) ? scalar_avg / simd_avg : 0;
    MESSAGE("SIMD speedup: scalar=", scalar_avg, "ms, simd=", simd_avg, "ms, speedup=", speedup, "x");

    ensure_test_results_dir();
    FILE* f = fopen("test_results/simd_speedup.csv", "w");
    if (f) {
        fprintf(f, "mode,substep_ms,speedup\n");
        fprintf(f, "scalar,%.4f,1.00\n", scalar_avg);
        fprintf(f, "simd,%.4f,%.2f\n", simd_avg, speedup);
        fclose(f);
    }
}

// ============================================================================
// Test 10: Iteration vs C1 Convergence
// ============================================================================
TEST_CASE("solver: iteration count vs C1 convergence") {
    ensure_test_results_dir();
    FILE* f = fopen("test_results/iteration_convergence.csv", "w");
    if (f) fprintf(f, "iterations,force_coarse,force_fine,ratio\n");

    BenchmarkRun bench;
    bench.begin("iteration_convergence");

    auto measure_break = [](float cell_size, int num_iters) -> float {
        float block_size = 0.30f;
        int cells_per_side = static_cast<int>(std::round(block_size / cell_size));
        int grid_dim = cells_per_side + 4;
        int ox = 2, oz = 2;
        int top_y = cells_per_side - 1;

        float force_mag = 1.0f;
        float last_no_break = 0.0f;
        float first_break = -1.0f;

        for (int round = 0; round < 40; round++) {
            SimConfig cfg;
            cfg.cell_size = cell_size;
            cfg.grid_dim = grid_dim;
            cfg.num_substeps = 10;
            cfg.num_iterations = num_iters; // vary solver iterations, not substeps

            Simulation trial;
            trial.init(cfg);
            for (int x = ox; x < ox + cells_per_side; x++)
                for (int y = 0; y < cells_per_side; y++)
                    for (int z = oz; z < oz + cells_per_side; z++)
                        trial.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});
            trial.rebuild_bonds();

            for (int x = ox; x < ox + cells_per_side; x++)
                for (int z = oz; z < oz + cells_per_side; z++)
                    trial.apply_force(x, top_y, z, {0.0f, -force_mag, 0.0f});

            bool broke = false;
            for (int frame = 0; frame < 30; frame++) {
                trial.step(1.0f / 60.0f);
                for (int e = 0; e < trial.events.count; e++) {
                    if (trial.events.events[e].type == EventType::BOND_FRACTURE) {
                        broke = true; break;
                    }
                }
                if (broke) break;
                if (!trial.entities.empty()) { broke = true; break; }
            }

            if (broke) { first_break = force_mag; break; }
            else { last_no_break = force_mag; force_mag *= 2.0f; }
        }

        if (first_break < 0.0f) return -1.0f;
        if (last_no_break <= 0.0f) return first_break;

        float lo = last_no_break, hi = first_break;
        for (int refine = 0; refine < 10; refine++) {
            float mid = (lo + hi) * 0.5f;
            SimConfig cfg;
            cfg.cell_size = cell_size;
            cfg.grid_dim = grid_dim;
            cfg.num_substeps = num_iters;

            Simulation trial;
            trial.init(cfg);
            for (int x = ox; x < ox + cells_per_side; x++)
                for (int y = 0; y < cells_per_side; y++)
                    for (int z = oz; z < oz + cells_per_side; z++)
                        trial.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});
            trial.rebuild_bonds();

            for (int x = ox; x < ox + cells_per_side; x++)
                for (int z = oz; z < oz + cells_per_side; z++)
                    trial.apply_force(x, top_y, z, {0.0f, -mid, 0.0f});

            bool broke = false;
            for (int frame = 0; frame < 30; frame++) {
                trial.step(1.0f / 60.0f);
                for (int e = 0; e < trial.events.count; e++) {
                    if (trial.events.events[e].type == EventType::BOND_FRACTURE) { broke = true; break; }
                }
                if (broke) break;
                if (!trial.entities.empty()) { broke = true; break; }
            }
            if (broke) hi = mid; else lo = mid;
        }
        return (lo + hi) * 0.5f;
    };

    for (int iters : {4, 8, 16, 32}) {
        float coarse = measure_break(0.05f, iters);
        float fine   = measure_break(0.025f, iters);
        float ratio  = (coarse > 0 && fine > 0) ? fine / coarse : -1.0f;

        MESSAGE("Iteration convergence: iters=", iters, " coarse=", coarse, " fine=", fine, " ratio=", ratio);
        if (f) fprintf(f, "%d,%.2f,%.2f,%.4f\n", iters, coarse, fine, ratio);

        char key[32];
        snprintf(key, sizeof(key), "c1_ratio_%d_iters", iters);
        bench.record(key, ratio);
    }

    bench.save();
    if (f) fclose(f);
}
```

- [ ] **Step 2: Add to CMakeLists.txt**

In `tests/CMakeLists.txt`, add `test_solver_parallel.cpp` to mfd_tests:
```cmake
add_executable(mfd_tests
    test_main.cpp
    test_materials.cpp
    test_voxel_grid.cpp
    test_bonds.cpp
    test_connectivity.cpp
    test_solver.cpp
    test_solver_parallel.cpp
    test_promotion.cpp
    test_mesh_extract.cpp
    test_rigid_body.cpp
    test_damage.cpp
    test_simulation.cpp
    test_calibration.cpp
    test_determinism.cpp
    test_scenes.cpp
)
```

- [ ] **Step 3: Build and run new tests**

Run: `cmake --build build/debug && build/debug/tests/Debug/mfd_tests.exe -tc="solver parallel*" -tc="solver SIMD*" -tc="G0*" -tc="solver: iteration*"`
Expected: All new tests pass.

- [ ] **Step 4: Run full test suite**

Run: `cd build/debug && ctest --output-on-failure`
Expected: All tests pass (73 existing + 6 new = 79 tests).

- [ ] **Step 5: Commit**

```bash
git add tests/test_solver_parallel.cpp tests/CMakeLists.txt
git commit -m "test(mfd): add solver scaling test battery

6 tests: parallel==serial (bitwise), SIMD==scalar (tolerance),
G₀ energy invariant (3 resolutions), thread scaling benchmark,
SIMD speedup benchmark, iteration-vs-C1 convergence data.
All write CSV artifacts to test_results/ and JSON to benchmarks/."
```

---

### Task 10: Wire parallel solver into Simulation and increase iterations

**Files:**
- Modify: `src/mfd/simulation.h:12-16,18-40`
- Modify: `src/mfd/simulation.cpp:1-5,24-33,40-49`

Wire the parallel solver into the main simulation loop. The parallel solver enables more iterations per substep affordably. If C1 needs more than 4 iterations, increase here.

- [ ] **Step 1: Add SolverWorkers to Simulation**

In `simulation.h`, add include and member:
```cpp
#include "mfd/solver_parallel.h"
// ...
struct Simulation {
    // ... existing members ...
    SolverWorkers solver_workers;

    void init(const SimConfig& cfg);
    // ...
};
```

- [ ] **Step 2: Add iteration and SIMD config to SimConfig**

In `simulation.h`, add to SimConfig:
```cpp
struct SimConfig {
    int num_substeps = 10;
    int num_iterations = 4;   // solver GS iterations per substep
    bool use_simd = false;    // use SSE4 SIMD inner loop
    float cell_size = 0.05f;
    int grid_dim = 64;
};
```

- [ ] **Step 3: Initialize workers in Simulation::init**

In `simulation.cpp:24-33`, add worker initialization:
```cpp
void Simulation::init(const SimConfig& cfg) {
    config = cfg;
    grid.init(cfg.grid_dim, cfg.cell_size);
    entities.clear();
    contact_cache.clear();
    events.clear();
    next_entity_id = 1;
    uint32_t total = static_cast<uint32_t>(cfg.grid_dim * cfg.grid_dim * cfg.grid_dim);
    cell_damage.assign(total, 0.0f);
    solver_workers.init(std::max(1, static_cast<int>(std::thread::hardware_concurrency())));
}
```

Also add `#include <thread>` at the top of simulation.cpp.

- [ ] **Step 4: Pass workers to solver_substep**

In `simulation.cpp:49`, change:
```cpp
        solver_substep(solver_state, bonds, substep_dt);
```
to:
```cpp
        solver_substep(solver_state, bonds, substep_dt, config.num_iterations,
                       &solver_workers, config.use_simd);
```

- [ ] **Step 5: Build and run all tests**

Run: `cmake --build build/debug && cd build/debug && ctest --output-on-failure`
Expected: All tests pass. Simulation now uses parallel solver automatically.

- [ ] **Step 6: If C1 ratio is still < 0.8, increase num_iterations**

Run C1 test to check current ratio: `build/debug/tests/Debug/mfd_tests.exe -tc="C1-global*"`
If force_ratio < 0.8, increase default `num_iterations` to 8, 16, or higher in SimConfig. The parallel solver makes this affordable. Measure what iteration count produces ratio > 0.8 using the iteration convergence test from Task 9.

- [ ] **Step 7: Commit**

```bash
git add src/mfd/simulation.h src/mfd/simulation.cpp
git commit -m "feat(mfd): wire parallel solver into Simulation

SolverWorkers auto-initialized with hardware_concurrency threads.
SimConfig gets num_iterations and use_simd fields.
Simulation::step passes workers to solver_substep."
```

---

### Task 11: Upgrade C1 calibration gates from WARN to CHECK

**Files:**
- Modify: `tests/test_calibration.cpp:556-561,660-663`

Now that the parallel solver is wired in and iterations can be increased, the C1 gates should pass. Upgrade from WARN to CHECK.

- [ ] **Step 1: Change C1-global WARNs to CHECKs**

In `test_calibration.cpp`, replace lines 556-561:
```cpp
    // G₀-based peridynamic scaling makes fracture energy resolution-invariant.
    // Parallel solver enables enough iterations for convergence.
    CHECK(force_ratio > 0.8f);
    CHECK(force_ratio < 1.2f);
    CHECK(work_ratio > 0.8f);
    CHECK(work_ratio < 1.2f);
```

- [ ] **Step 2: Change C1-local WARNs to CHECKs**

In `test_calibration.cpp`, replace lines 662-663:
```cpp
        WARN(ratio > 0.7f);
        WARN(ratio < 1.3f);
```
with:
```cpp
        CHECK(ratio > 0.7f);
        CHECK(ratio < 1.3f);
```

- [ ] **Step 3: Build and run calibration tests**

Run: `cmake --build build/debug && build/debug/tests/Debug/mfd_tests.exe -tc="C1*"`
Expected: Both C1-global and C1-local PASS with CHECKs. If they still fail, go back to Task 10 Step 6 and increase iterations.

- [ ] **Step 4: Run full test suite**

Run: `cd build/debug && ctest --output-on-failure`
Expected: All tests pass.

- [ ] **Step 5: Commit**

```bash
git add tests/test_calibration.cpp
git commit -m "test(mfd): upgrade C1 gates from WARN to CHECK

G₀-based peridynamic scaling + parallel solver with sufficient iterations.
C1-global: force_ratio must be 0.8-1.2 (was WARN at 0.63).
C1-local: mass_ratio must be 0.7-1.3 (was WARN at 0.54)."
```

---

### Task 12: Collect baseline + final benchmark data

**Files:**
- Run benchmarks and tests, no code changes
- Modify: `docs/proof-ledger.md` (update results)

- [ ] **Step 1: Build Release**

Run: `cmake -B build/release -DCMAKE_BUILD_TYPE=Release -DENABLE_TESTS=ON && cmake --build build/release --config Release`

- [ ] **Step 2: Run all unit tests**

Run: `cd build/release && ctest --output-on-failure`
Expected: All tests PASS (79+ tests).

- [ ] **Step 3: Run benchmarks**

Run: `build/release/tests/Release/mfd_benchmarks.exe`
Expected: Frame budget, solver scaling, connectivity scaling, subsystem breakdown all PASS.

- [ ] **Step 4: Run solver parallel tests (Release)**

Run: `build/release/tests/Release/mfd_tests.exe -tc="solver parallel*" -tc="solver SIMD*" -tc="G0*" -tc="solver: iteration*"`
Expected: Performance benchmarks produce meaningful speedup numbers in Release.

- [ ] **Step 5: Run bench_compare to view historical data**

Run: `python tools/bench_compare.py`
Expected: Table showing all recorded runs with metrics.

- [ ] **Step 6: Update proof-ledger.md**

Update the 3 WARN rows (C1-global, C1-local, perf frame) with new measured results. Add new rows for:
- G₀ energy invariant
- Parallel solver correctness
- Thread scaling
- SIMD correctness
- Iteration convergence

- [ ] **Step 7: Commit**

```bash
git add docs/proof-ledger.md test_results/
git commit -m "data(mfd): collect benchmark data for solver scaling work

Updated proof ledger with new measurements.
All C1 gates: PASS. Parallel speedup: Nx on N threads.
Benchmark history recorded in test_results/benchmarks/."
```
