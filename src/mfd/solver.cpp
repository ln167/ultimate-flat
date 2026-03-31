#include "mfd/solver.h"
#include "mfd/interaction_zone.h"
#include "mfd/solver_parallel.h"
#include "mfd/bonds.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"
#include "profiler.h"
#include <cmath>
#include <cstring>
#include <algorithm>

void SolverState::init(uint32_t n) {
    count = n;
    px.assign(n, 0.0f); py.assign(n, 0.0f); pz.assign(n, 0.0f);
    prev_px.assign(n, 0.0f); prev_py.assign(n, 0.0f); prev_pz.assign(n, 0.0f);
    vx.assign(n, 0.0f); vy.assign(n, 0.0f); vz.assign(n, 0.0f);
    inv_mass.assign(n, 0.0f);
    active_cells.clear();
    active_count = 0;
}

void init_solver_from_grid(SolverState& state, const VoxelGrid& grid,
                           const InteractionZone* zone) {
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
                bool dynamic = is_solid(static_cast<MaterialId>(cell.material_id));
                // With a zone, only cells inside the zone are dynamic.
                // Outside cells get inv_mass=0 (static anchor).
                if (dynamic && zone && !zone->contains(x, y, z))
                    dynamic = false;
                if (dynamic) {
                    float density = get_material(static_cast<MaterialId>(cell.material_id)).density;
                    float mass = density * cell_vol;
                    state.inv_mass[idx] = (mass > 0.0f) ? 1.0f / mass : 0.0f;
                } else {
                    state.inv_mass[idx] = 0.0f;
                }
            }
        }
    }

    // Build active cell index: only cells with positive inv_mass.
    // Predict and velocity loops iterate this instead of scanning all cells.
    state.active_cells.clear();
    state.active_cells.reserve(total / 4); // rough estimate
    for (uint32_t i = 0; i < total; i++) {
        if (state.inv_mass[i] > 0.0f) {
            state.active_cells.push_back(i);
        }
    }
    state.active_count = static_cast<uint32_t>(state.active_cells.size());
}

void merge_new_cells_into_solver(SolverState& state, const VoxelGrid& grid,
                                  const InteractionZone* zone) {
    uint32_t total = static_cast<uint32_t>(grid.dim * grid.dim * grid.dim);

    // Ensure arrays are sized for the grid (may already be correct)
    if (state.count != total) {
        // Grid dimension changed — fall back to full init
        init_solver_from_grid(state, grid, zone);
        return;
    }

    float cell_vol = grid.cell_size * grid.cell_size * grid.cell_size;
    for (int z = 0; z < grid.dim; z++) {
        for (int y = 0; y < grid.dim; y++) {
            for (int x = 0; x < grid.dim; x++) {
                uint32_t idx = static_cast<uint32_t>(grid.index(x, y, z));
                auto cell = grid.get(x, y, z);
                bool should_be_dynamic = is_solid(static_cast<MaterialId>(cell.material_id));
                if (should_be_dynamic && zone && !zone->contains(x, y, z))
                    should_be_dynamic = false;

                if (should_be_dynamic && state.inv_mass[idx] == 0.0f) {
                    // NEW dynamic cell (was static/air, now solid from demotion).
                    // Initialize to cell center with zero velocity.
                    Vec3 center = grid.cell_center(x, y, z);
                    state.px[idx] = center.x;
                    state.py[idx] = center.y;
                    state.pz[idx] = center.z;
                    state.prev_px[idx] = center.x;
                    state.prev_py[idx] = center.y;
                    state.prev_pz[idx] = center.z;
                    state.vx[idx] = 0.0f;
                    state.vy[idx] = 0.0f;
                    state.vz[idx] = 0.0f;
                    float density = get_material(static_cast<MaterialId>(cell.material_id)).density;
                    float mass = density * cell_vol;
                    state.inv_mass[idx] = (mass > 0.0f) ? 1.0f / mass : 0.0f;
                } else if (!should_be_dynamic && state.inv_mass[idx] > 0.0f) {
                    // Cell became static (removed from zone or turned to air).
                    state.inv_mass[idx] = 0.0f;
                }
                // Existing dynamic cells: positions/velocities PRESERVED.
            }
        }
    }

    // Rebuild active cell index
    state.active_cells.clear();
    state.active_cells.reserve(total / 4);
    for (uint32_t i = 0; i < total; i++) {
        if (state.inv_mass[i] > 0.0f) {
            state.active_cells.push_back(i);
        }
    }
    state.active_count = static_cast<uint32_t>(state.active_cells.size());
}

// Context for parallel bond solve dispatch
struct SolveCtx {
    SolverState* state;
    BondSystem* bonds;
    float inv_dt2;            // pre-computed 1/(dt*dt)
    uint32_t range_start;     // offset into the global bond array
};

// Optimized bond constraint solve:
// - Pre-computed inv_dt2 (not recomputed per bond)
// - Branchless broken-bond handling (multiply by mask instead of branching)
// - rsqrt approximation would go here for SIMD path
static void solve_bonds_range(void* ctx_ptr, uint32_t local_start, uint32_t local_end) {
    auto* ctx = static_cast<SolveCtx*>(ctx_ptr);
    SolverState& state = *ctx->state;
    BondSystem& bonds = *ctx->bonds;
    float inv_dt2 = ctx->inv_dt2;
    uint32_t global_start = ctx->range_start;

    // Local pointers for tighter inner loop (helps compiler avoid aliasing concerns)
    float* __restrict spx = state.px.data();
    float* __restrict spy = state.py.data();
    float* __restrict spz = state.pz.data();
    const float* __restrict sim = state.inv_mass.data();
    float* __restrict blam = bonds.lambda.data();
    const float* __restrict bcomp = bonds.compliance.data();
    const float* __restrict brest = bonds.rest_distance.data();
    const uint8_t* __restrict bbrk = bonds.broken.data();
    const uint32_t* __restrict bca = bonds.cell_a.data();
    const uint32_t* __restrict bcb = bonds.cell_b.data();

    for (uint32_t local_b = local_start; local_b < local_end; local_b++) {
        uint32_t b = global_start + local_b;

        // Branchless broken check: mask is 1.0 for active, 0.0 for broken
        // This avoids branch misprediction (~14 cycles per mispredict on Skylake)
        float active = 1.0f - static_cast<float>(bbrk[b]);

        uint32_t ia = bca[b], ib = bcb[b];
        float dx = spx[ia] - spx[ib];
        float dy = spy[ia] - spy[ib];
        float dz = spz[ia] - spz[ib];
        float dist_sq = dx*dx + dy*dy + dz*dz;

        // Branchless distance check: if dist_sq < eps, set inv_dist to 0 (zeroes correction)
        float dist = std::sqrt(dist_sq);
        float safe_dist = dist + 1e-20f; // avoid div-by-zero without branch
        float inv_dist = 1.0f / safe_dist;
        float dist_mask = (dist > 1e-7f) ? 1.0f : 0.0f;
        inv_dist *= dist_mask;

        float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
        float C = dist - brest[b];
        float w_a = sim[ia], w_b = sim[ib];
        float alpha_tilde = bcomp[b] * inv_dt2;
        float denom = w_a + w_b + alpha_tilde;

        // Branchless denom check
        float safe_denom = denom + 1e-20f;
        float denom_mask = (denom > 1e-10f) ? 1.0f : 0.0f;

        float delta_lambda = -(C + alpha_tilde * blam[b]) / safe_denom;
        delta_lambda *= active * dist_mask * denom_mask; // zero out if broken, degenerate, or zero denom

        blam[b] += delta_lambda;
        float corr_a = w_a * delta_lambda;
        float corr_b = w_b * delta_lambda;
        spx[ia] += nx * corr_a;
        spy[ia] += ny * corr_a;
        spz[ia] += nz * corr_a;
        spx[ib] -= nx * corr_b;
        spy[ib] -= ny * corr_b;
        spz[ib] -= nz * corr_b;
    }
}

void recover_bond_forces(SolverState& state, BondSystem& bonds, float inv_dt2) {
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) {
            bonds.lambda[b] = 0.0f;
            bonds.force[b] = 0.0f;
            continue;
        }
        uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
        float dx = state.px[ia] - state.px[ib];
        float dy = state.py[ia] - state.py[ib];
        float dz = state.pz[ia] - state.pz[ib];
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        float C = dist - bonds.rest_distance[b];
        float alpha_tilde = bonds.compliance[b] * inv_dt2;
        // Constitutive relation: lambda = -C / alpha_tilde
        // For very stiff bonds (tiny alpha_tilde), C is also tiny at convergence,
        // so lambda = -C/alpha_tilde is well-defined and represents the physical force.
        bonds.lambda[b] = (alpha_tilde > 1e-30f) ? -C / alpha_tilde : 0.0f;
        bonds.force[b] = std::abs(bonds.lambda[b]) * inv_dt2;
    }
}

void solver_substep(SolverState& state, BondSystem& bonds, float dt,
                    int num_iterations, SolverWorkers* workers, bool use_simd) {
    float inv_dt2 = 1.0f / (dt * dt);
    const uint32_t* __restrict ac = state.active_cells.data();
    uint32_t ac_count = state.active_count;

    // 1. PREDICT: x_pred = x + v*dt, with gravity
    {
        PROFILE_SCOPE("predict");
        float neg_g_dt = -9.81f * dt;
        if (ac_count > 0) {
            for (uint32_t a = 0; a < ac_count; a++) {
                uint32_t i = ac[a];
                state.prev_px[i] = state.px[i];
                state.prev_py[i] = state.py[i];
                state.prev_pz[i] = state.pz[i];
                state.vy[i] += neg_g_dt;
                state.px[i] += state.vx[i] * dt;
                state.py[i] += state.vy[i] * dt;
                state.pz[i] += state.vz[i] * dt;
            }
        } else {
            for (uint32_t i = 0; i < state.count; i++) {
                if (state.inv_mass[i] <= 0.0f) continue;
                state.prev_px[i] = state.px[i];
                state.prev_py[i] = state.py[i];
                state.prev_pz[i] = state.pz[i];
                state.vy[i] += neg_g_dt;
                state.px[i] += state.vx[i] * dt;
                state.py[i] += state.vy[i] * dt;
                state.pz[i] += state.vz[i] * dt;
            }
        }
    }

    // 2. Reset lambdas
    if (bonds.count > 0) {
        std::memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
    }

    // 3. SOLVE: N iterations x 6 colors
    {
        PROFILE_SCOPE("bond_solve");
        bool use_parallel = (workers != nullptr && workers->thread_count() > 1);
        for (int iter = 0; iter < num_iterations; iter++) {
            if (use_parallel) {
                for (int color = 0; color < 6; color++) {
                    uint32_t start = bonds.color_offsets[color];
                    uint32_t end = bonds.color_offsets[color + 1];
                    uint32_t color_count = end - start;
                    if (color_count == 0) continue;
                    SolveCtx ctx{&state, &bonds, inv_dt2, start};
                    workers->dispatch(solve_bonds_range, &ctx, color_count);
                }
            } else {
                SolveCtx ctx{&state, &bonds, inv_dt2, 0};
                solve_bonds_range(&ctx, 0, bonds.count);
            }
        }
    }

    // 4. Force recovery: solver-independent constitutive relation
    recover_bond_forces(state, bonds, inv_dt2);

    // 5. VELOCITY UPDATE: v = (x - x_prev) / dt
    {
        PROFILE_SCOPE("velocity_update");
        float inv_dt = 1.0f / dt;
        if (ac_count > 0) {
            for (uint32_t a = 0; a < ac_count; a++) {
                uint32_t i = ac[a];
                state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
                state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
                state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
            }
        } else {
            for (uint32_t i = 0; i < state.count; i++) {
                if (state.inv_mass[i] <= 0.0f) continue;
                state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
                state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
                state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
            }
        }
    }
}
