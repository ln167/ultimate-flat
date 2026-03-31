// Algorithm 9: Geometric Multigrid (V-Cycle) Preconditioned XPBD
// Reference: docs/solver-algorithms.md, Algorithm 9
// Papers: MGPBD (Li et al. 2025 SIGGRAPH) -- multigrid for XPBD
//
// Strategy:
//   1. Pre-smooth: 1 GS iteration (standard XPBD bond solve)
//   2. Compute constraint residual as positional error on the grid
//   3. Run V-cycle on the grid Laplacian to get a correction
//   4. Apply correction to positions
//   5. Post-smooth: remaining GS iterations
//
// The V-cycle uses geometric coarsening (2x per level) with:
//   - Restriction: 2x2x2 cell averaging (weighted by mass)
//   - Prolongation: injection (each fine cell gets parent coarse value)
//   - Smoother: damped Jacobi on the grid Laplacian
//   - Coarse operator: Galerkin projection (k_coarse ~ 8 * k_fine for 3D)
//
// This is still experimental but now runs a REAL V-cycle, not placeholder GS.

#include "variant/domains/solver_variants.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>
#include <vector>

// ── Multigrid level data ──

struct MGLevel {
    int dim;
    uint32_t count;
    std::vector<float> px, py, pz;         // correction (x)
    std::vector<float> rhs_x, rhs_y, rhs_z; // right-hand side (b)
    std::vector<float> inv_mass;            // active mask
    std::vector<float> temp_x, temp_y, temp_z; // scratch for Jacobi

    void init(int d) {
        dim = d;
        count = static_cast<uint32_t>(d * d * d);
        px.assign(count, 0.0f); py.assign(count, 0.0f); pz.assign(count, 0.0f);
        rhs_x.assign(count, 0.0f); rhs_y.assign(count, 0.0f); rhs_z.assign(count, 0.0f);
        inv_mass.assign(count, 0.0f);
        temp_x.assign(count, 0.0f); temp_y.assign(count, 0.0f); temp_z.assign(count, 0.0f);
    }

    uint32_t index(int x, int y, int z) const {
        return static_cast<uint32_t>(x + y * dim + z * dim * dim);
    }
};

// ── Jacobi smoother ──
// Solves A*x = b where A is the grid Laplacian: A_diag = n_neighbors * k, A_off = -k.
// Damped Jacobi with omega = 2/3 (optimal for 3D Laplacian).

static void jacobi_smooth(MGLevel& level, float stiffness, int iterations) {
    int d = level.dim;
    float k = stiffness;
    float omega = 2.0f / 3.0f;
    float one_minus = 1.0f - omega;

    for (int iter = 0; iter < iterations; iter++) {
        for (int z = 0; z < d; z++) {
            for (int y = 0; y < d; y++) {
                for (int x = 0; x < d; x++) {
                    uint32_t idx = level.index(x, y, z);
                    if (level.inv_mass[idx] <= 0.0f) {
                        level.temp_x[idx] = 0.0f;
                        level.temp_y[idx] = 0.0f;
                        level.temp_z[idx] = 0.0f;
                        continue;
                    }

                    // Sum neighbor values (off-diagonal contribution)
                    float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                    int neighbors = 0;

                    // 6-connected neighbors
                    int offsets[6][3] = {{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,1}};
                    for (int n = 0; n < 6; n++) {
                        int nx = x + offsets[n][0], ny = y + offsets[n][1], nz = z + offsets[n][2];
                        if (nx >= 0 && nx < d && ny >= 0 && ny < d && nz >= 0 && nz < d) {
                            uint32_t ni = level.index(nx, ny, nz);
                            if (level.inv_mass[ni] > 0.0f) {
                                sx += level.px[ni];
                                sy += level.py[ni];
                                sz += level.pz[ni];
                                neighbors++;
                            }
                        }
                    }

                    float actual_diag = static_cast<float>(neighbors) * k;
                    if (actual_diag < 1e-10f) {
                        level.temp_x[idx] = 0.0f;
                        level.temp_y[idx] = 0.0f;
                        level.temp_z[idx] = 0.0f;
                        continue;
                    }
                    float inv_d = 1.0f / actual_diag;

                    // Jacobi update: x_new = (rhs + k * sum_neighbors) / (neighbors * k)
                    level.temp_x[idx] = (level.rhs_x[idx] + k * sx) * inv_d;
                    level.temp_y[idx] = (level.rhs_y[idx] + k * sy) * inv_d;
                    level.temp_z[idx] = (level.rhs_z[idx] + k * sz) * inv_d;
                }
            }
        }

        // Damped update
        for (uint32_t i = 0; i < level.count; i++) {
            level.px[i] = one_minus * level.px[i] + omega * level.temp_x[i];
            level.py[i] = one_minus * level.py[i] + omega * level.temp_y[i];
            level.pz[i] = one_minus * level.pz[i] + omega * level.temp_z[i];
        }
    }
}

// ── Compute residual: r = b - A*x ──
// Stores result into rhs arrays (destructive — save rhs before calling).

static void compute_residual(MGLevel& level, float stiffness) {
    int d = level.dim;
    float k = stiffness;

    for (int z = 0; z < d; z++) {
        for (int y = 0; y < d; y++) {
            for (int x = 0; x < d; x++) {
                uint32_t idx = level.index(x, y, z);
                if (level.inv_mass[idx] <= 0.0f) {
                    level.rhs_x[idx] = 0.0f;
                    level.rhs_y[idx] = 0.0f;
                    level.rhs_z[idx] = 0.0f;
                    continue;
                }

                // A*x: Laplacian operator
                float ax_val = 0.0f, ay_val = 0.0f, az_val = 0.0f;
                int neighbors = 0;
                int offsets[6][3] = {{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,1}};
                for (int n = 0; n < 6; n++) {
                    int nx = x + offsets[n][0], ny = y + offsets[n][1], nz = z + offsets[n][2];
                    if (nx >= 0 && nx < d && ny >= 0 && ny < d && nz >= 0 && nz < d) {
                        uint32_t ni = level.index(nx, ny, nz);
                        if (level.inv_mass[ni] > 0.0f) {
                            ax_val -= k * level.px[ni];
                            ay_val -= k * level.py[ni];
                            az_val -= k * level.pz[ni];
                            neighbors++;
                        }
                    }
                }
                float diag = static_cast<float>(neighbors) * k;
                ax_val += diag * level.px[idx];
                ay_val += diag * level.py[idx];
                az_val += diag * level.pz[idx];

                // r = b - A*x
                level.rhs_x[idx] -= ax_val;
                level.rhs_y[idx] -= ay_val;
                level.rhs_z[idx] -= az_val;
            }
        }
    }
}

// ── Restriction: fine -> coarse (2x2x2 mass-weighted averaging) ──

static void restrict_level(const MGLevel& fine, MGLevel& coarse) {
    int cd = coarse.dim;
    for (int cz = 0; cz < cd; cz++) {
        for (int cy = 0; cy < cd; cy++) {
            for (int cx = 0; cx < cd; cx++) {
                float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                float w = 0.0f;
                for (int dz = 0; dz < 2; dz++) {
                    for (int dy = 0; dy < 2; dy++) {
                        for (int dx = 0; dx < 2; dx++) {
                            int fx = cx * 2 + dx, fy = cy * 2 + dy, fz = cz * 2 + dz;
                            if (fx < fine.dim && fy < fine.dim && fz < fine.dim) {
                                uint32_t fi = fine.index(fx, fy, fz);
                                if (fine.inv_mass[fi] > 0.0f) {
                                    sx += fine.rhs_x[fi];
                                    sy += fine.rhs_y[fi];
                                    sz += fine.rhs_z[fi];
                                    w += 1.0f;
                                }
                            }
                        }
                    }
                }
                uint32_t ci = coarse.index(cx, cy, cz);
                if (w > 0.0f) {
                    // Sum (not average) for residual restriction
                    coarse.rhs_x[ci] = sx;
                    coarse.rhs_y[ci] = sy;
                    coarse.rhs_z[ci] = sz;
                    coarse.inv_mass[ci] = 1.0f;
                } else {
                    coarse.rhs_x[ci] = 0.0f;
                    coarse.rhs_y[ci] = 0.0f;
                    coarse.rhs_z[ci] = 0.0f;
                    coarse.inv_mass[ci] = 0.0f;
                }
            }
        }
    }
}

// ── Prolongation: coarse -> fine (injection) ──

static void prolongate_level(const MGLevel& coarse, MGLevel& fine) {
    int cd = coarse.dim;
    for (int cz = 0; cz < cd; cz++) {
        for (int cy = 0; cy < cd; cy++) {
            for (int cx = 0; cx < cd; cx++) {
                uint32_t ci = coarse.index(cx, cy, cz);
                float ex = coarse.px[ci], ey = coarse.py[ci], ez = coarse.pz[ci];
                for (int dz = 0; dz < 2; dz++) {
                    for (int dy = 0; dy < 2; dy++) {
                        for (int dx = 0; dx < 2; dx++) {
                            int fx = cx * 2 + dx, fy = cy * 2 + dy, fz = cz * 2 + dz;
                            if (fx < fine.dim && fy < fine.dim && fz < fine.dim) {
                                uint32_t fi = fine.index(fx, fy, fz);
                                if (fine.inv_mass[fi] > 0.0f) {
                                    fine.px[fi] += ex;
                                    fine.py[fi] += ey;
                                    fine.pz[fi] += ez;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

// ── Cached hierarchy (allocated once, reused across substeps) ──

static std::vector<MGLevel>* s_mg_levels = nullptr;
static std::vector<float>* s_mg_res_x = nullptr;
static std::vector<float>* s_mg_res_y = nullptr;
static std::vector<float>* s_mg_res_z = nullptr;
static int s_mg_grid_dim = 0;

static void ensure_mg_hierarchy(int grid_dim, uint32_t state_count) {
    if (s_mg_grid_dim == grid_dim && s_mg_levels) return; // reuse

    if (!s_mg_levels) s_mg_levels = new std::vector<MGLevel>();
    if (!s_mg_res_x) s_mg_res_x = new std::vector<float>();
    if (!s_mg_res_y) s_mg_res_y = new std::vector<float>();
    if (!s_mg_res_z) s_mg_res_z = new std::vector<float>();

    s_mg_levels->clear();
    int d = grid_dim;
    while (d >= 2) {
        MGLevel lvl;
        lvl.init(d);
        s_mg_levels->push_back(std::move(lvl));
        d = d / 2;
    }
    s_mg_res_x->resize(state_count);
    s_mg_res_y->resize(state_count);
    s_mg_res_z->resize(state_count);
    s_mg_grid_dim = grid_dim;
}

static void reset_mg_levels() {
    for (auto& lvl : *s_mg_levels) {
        std::memset(lvl.px.data(), 0, lvl.count * sizeof(float));
        std::memset(lvl.py.data(), 0, lvl.count * sizeof(float));
        std::memset(lvl.pz.data(), 0, lvl.count * sizeof(float));
        std::memset(lvl.rhs_x.data(), 0, lvl.count * sizeof(float));
        std::memset(lvl.rhs_y.data(), 0, lvl.count * sizeof(float));
        std::memset(lvl.rhs_z.data(), 0, lvl.count * sizeof(float));
    }
}

// ── V-cycle (uses cached save buffers per level to avoid allocation) ──

// Per-level rhs save buffers (cached alongside hierarchy)
static std::vector<std::vector<float>> s_save_rhs_x, s_save_rhs_y, s_save_rhs_z;

static void vcycle(std::vector<MGLevel>& levels, int level_idx,
                   float stiffness, int smooth_iters) {
    if (level_idx == static_cast<int>(levels.size()) - 1) {
        jacobi_smooth(levels[level_idx], stiffness, smooth_iters * 4);
        return;
    }

    // Pre-smooth
    jacobi_smooth(levels[level_idx], stiffness, smooth_iters);

    // Save rhs using cached buffers (no allocation)
    MGLevel& fine = levels[level_idx];
    if (static_cast<int>(s_save_rhs_x.size()) <= level_idx) {
        s_save_rhs_x.resize(levels.size());
        s_save_rhs_y.resize(levels.size());
        s_save_rhs_z.resize(levels.size());
    }
    auto& sx = s_save_rhs_x[level_idx];
    auto& sy = s_save_rhs_y[level_idx];
    auto& sz = s_save_rhs_z[level_idx];
    sx.resize(fine.count); sy.resize(fine.count); sz.resize(fine.count);
    std::memcpy(sx.data(), fine.rhs_x.data(), fine.count * sizeof(float));
    std::memcpy(sy.data(), fine.rhs_y.data(), fine.count * sizeof(float));
    std::memcpy(sz.data(), fine.rhs_z.data(), fine.count * sizeof(float));

    // Compute residual
    compute_residual(fine, stiffness);

    // Restrict residual to coarser level
    MGLevel& coarse = levels[level_idx + 1];
    std::memset(coarse.px.data(), 0, coarse.count * sizeof(float));
    std::memset(coarse.py.data(), 0, coarse.count * sizeof(float));
    std::memset(coarse.pz.data(), 0, coarse.count * sizeof(float));
    restrict_level(fine, coarse);

    float coarse_stiffness = stiffness * 8.0f;
    vcycle(levels, level_idx + 1, coarse_stiffness, smooth_iters);

    // Prolongate correction back to fine level
    prolongate_level(coarse, fine);

    // Restore rhs from cached save buffers
    std::memcpy(fine.rhs_x.data(), sx.data(), fine.count * sizeof(float));
    std::memcpy(fine.rhs_y.data(), sy.data(), fine.count * sizeof(float));
    std::memcpy(fine.rhs_z.data(), sz.data(), fine.count * sizeof(float));

    // Post-smooth
    jacobi_smooth(fine, stiffness, smooth_iters);
}

// ── Bond solve kernel (same as baseline) ──

static void mg_solve_bonds(SolverState& state, BondSystem& bonds,
                           float inv_dt2, uint32_t start, uint32_t end) {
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

    for (uint32_t b = start; b < end; b++) {
        float active = 1.0f - static_cast<float>(bbrk[b]);
        uint32_t ia = bca[b], ib = bcb[b];
        float dx = spx[ia] - spx[ib];
        float dy = spy[ia] - spy[ib];
        float dz = spz[ia] - spz[ib];
        float dist_sq = dx*dx + dy*dy + dz*dz;
        float dist = std::sqrt(dist_sq);
        float safe_dist = dist + 1e-20f;
        float inv_dist = 1.0f / safe_dist;
        float dist_mask = (dist > 1e-7f) ? 1.0f : 0.0f;
        inv_dist *= dist_mask;
        float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
        float C = dist - brest[b];
        float w_a = sim[ia], w_b = sim[ib];
        float alpha_tilde = bcomp[b] * inv_dt2;
        float denom = w_a + w_b + alpha_tilde;
        float safe_denom = denom + 1e-20f;
        float denom_mask = (denom > 1e-10f) ? 1.0f : 0.0f;
        float delta_lambda = -(C + alpha_tilde * blam[b]) / safe_denom;
        delta_lambda *= active * dist_mask * denom_mask;
        blam[b] += delta_lambda;
        float corr_a = w_a * delta_lambda;
        float corr_b = w_b * delta_lambda;
        spx[ia] += nx * corr_a; spy[ia] += ny * corr_a; spz[ia] += nz * corr_a;
        spx[ib] -= nx * corr_b; spy[ib] -= ny * corr_b; spz[ib] -= nz * corr_b;
    }
}

// ── Multigrid-preconditioned XPBD solver substep ──
//
// 1. Predict
// 2. Reset lambdas
// 3. Pre-smooth: 1 GS iteration
// 4. Compute constraint residual as position error
// 5. Build multigrid hierarchy, run V-cycle
// 6. Apply multigrid correction to positions
// 7. Post-smooth: remaining GS iterations
// 8. Force recovery + velocity update

void solver_multigrid_substep(SolverState& state, BondSystem& bonds,
                              float dt, int num_iterations,
                              SolverWorkers* workers, bool use_simd) {
    (void)workers;
    (void)use_simd;

    float inv_dt2 = 1.0f / (dt * dt);

    // 1. PREDICT
    float neg_g_dt = -9.81f * dt;
    const uint32_t* __restrict ac = state.active_cells.data();
    uint32_t ac_count = state.active_count;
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

    // 2. Reset lambdas
    if (bonds.count > 0) {
        std::memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
    }

    // Determine grid_dim from state.count (cube root)
    int grid_dim = 1;
    while (grid_dim * grid_dim * grid_dim < static_cast<int>(state.count)) grid_dim++;

    // Determine stiffness from first bond's compliance (uniform for now)
    float bond_stiffness = 1e6f; // default
    if (bonds.count > 0 && bonds.compliance[0] > 0.0f) {
        bond_stiffness = 1.0f / bonds.compliance[0];
    }

    // 3. Pre-smooth: 1 GS iteration (standard bond solve)
    int pre_smooth = 1;
    int post_smooth = num_iterations > 1 ? num_iterations - 1 : 1;

    for (int iter = 0; iter < pre_smooth; iter++) {
        mg_solve_bonds(state, bonds, inv_dt2, 0, bonds.count);
    }

    // 4. Compute constraint residual as position error
    // Use cached scratch buffers (no allocation)
    ensure_mg_hierarchy(grid_dim, state.count);
    auto& res_x = *s_mg_res_x;
    auto& res_y = *s_mg_res_y;
    auto& res_z = *s_mg_res_z;
    std::memset(res_x.data(), 0, state.count * sizeof(float));
    std::memset(res_y.data(), 0, state.count * sizeof(float));
    std::memset(res_z.data(), 0, state.count * sizeof(float));

    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
        float dx = state.px[ia] - state.px[ib];
        float dy = state.py[ia] - state.py[ib];
        float dz = state.pz[ia] - state.pz[ib];
        float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
        if (dist < 1e-7f) continue;

        float inv_dist = 1.0f / dist;
        float C = dist - bonds.rest_distance[b];
        float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;

        float fx = -C * nx, fy = -C * ny, fz = -C * nz;
        res_x[ia] += fx; res_y[ia] += fy; res_z[ia] += fz;
        res_x[ib] -= fx; res_y[ib] -= fy; res_z[ib] -= fz;
    }

    // 5. Use cached multigrid hierarchy (zero positions/rhs, keep structure)
    auto& levels = *s_mg_levels;
    reset_mg_levels();

    if (levels.size() >= 2) {
        // Initialize fine level with residual and mass
        MGLevel& fine = levels[0];
        for (uint32_t i = 0; i < state.count && i < fine.count; i++) {
            fine.rhs_x[i] = res_x[i];
            fine.rhs_y[i] = res_y[i];
            fine.rhs_z[i] = res_z[i];
            fine.inv_mass[i] = state.inv_mass[i];
        }

        // Copy mass to coarse levels (needed for smoother)
        for (size_t lvl = 1; lvl < levels.size(); lvl++) {
            int cd = levels[lvl].dim;
            for (int cz = 0; cz < cd; cz++)
                for (int cy = 0; cy < cd; cy++)
                    for (int cx = 0; cx < cd; cx++) {
                        bool has_active = false;
                        for (int dz = 0; dz < 2 && !has_active; dz++)
                            for (int dy = 0; dy < 2 && !has_active; dy++)
                                for (int dx = 0; dx < 2 && !has_active; dx++) {
                                    int fx = cx*2+dx, fy = cy*2+dy, fz = cz*2+dz;
                                    if (fx < levels[lvl-1].dim && fy < levels[lvl-1].dim && fz < levels[lvl-1].dim) {
                                        uint32_t fi = levels[lvl-1].index(fx, fy, fz);
                                        if (levels[lvl-1].inv_mass[fi] > 0.0f) has_active = true;
                                    }
                                }
                        levels[lvl].inv_mass[levels[lvl].index(cx, cy, cz)] = has_active ? 1.0f : 0.0f;
                    }
        }

        // Run V-cycle (2 smoothing iterations per level)
        vcycle(levels, 0, bond_stiffness, 2);

        // 6. Apply multigrid correction to positions
        // Scale by a relaxation factor to prevent overshooting
        float mg_relax = 0.5f;
        for (uint32_t a = 0; a < ac_count; a++) {
            uint32_t i = ac[a];
            if (i < fine.count) {
                state.px[i] += fine.px[i] * mg_relax;
                state.py[i] += fine.py[i] * mg_relax;
                state.pz[i] += fine.pz[i] * mg_relax;
            }
        }
    }

    // 7. Post-smooth: remaining GS iterations
    for (int iter = 0; iter < post_smooth; iter++) {
        mg_solve_bonds(state, bonds, inv_dt2, 0, bonds.count);
    }

    // 8. Force recovery: solver-independent constitutive relation
    recover_bond_forces(state, bonds, inv_dt2);

    // 9. Velocity update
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
